// The strict frontend and compiler share the source and its diagnostic coordinates.
#include "runtime/interface_engine/ui_piece_check.h"

#include "compute/live/audio_gate.h"
#include "protocol/base/load_log.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/platform/schedule.h"
#include "runtime/interface_engine/ui_audio_defs.h"
#include "runtime/interface_engine/ui_defs.h"
#include "runtime/interface_engine/ui_piece_check_internal.h"

#include "Luau/Ast.h"
#include "Luau/BuiltinDefinitions.h"
#include "Luau/BytecodeBuilder.h"
#include "Luau/Common.h"
#include "Luau/Compiler.h"
#include "Luau/Config.h"
#include "Luau/ConfigResolver.h"
#include "Luau/Error.h"
#include "Luau/FileResolver.h"
#include "Luau/Frontend.h"
#include "Luau/Module.h"
#include "Luau/Normalize.h"
#include "Luau/OverloadResolver.h"
#include "Luau/ParseResult.h"
#include "Luau/TypeArena.h"
#include "Luau/TypeFunction.h"
#include "Luau/TypePack.h"
#include "Luau/UnifierSharedState.h"

#include <cstddef>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

LUAU_FASTINT(DebugLuauTypeFunctionRuntimeHeapLimit)
LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)

namespace caliper_ui {
namespace {

constexpr const char* kUiModuleName = "ui.luau";
constexpr int kTypeFunctionHeapLimitBytes = 4 * 1024 * 1024;

struct InMemoryFileResolver : Luau::FileResolver {
    std::unordered_map<Luau::ModuleName, std::string> sources;

    std::optional<Luau::SourceCode> readSource(const Luau::ModuleName& name) override {
        auto it = sources.find(name);
        if (it == sources.end())
            return std::nullopt;
        return Luau::SourceCode{it->second, Luau::SourceCode::Module};
    }

    std::optional<Luau::ModuleInfo> resolveModule(
        const Luau::ModuleInfo* /*context*/,
        Luau::AstExpr* /*expr*/,
        const Luau::TypeCheckLimits& /*limits*/
    ) override {
        return std::nullopt;
    }
};

struct StrictConfigResolver : Luau::ConfigResolver {
    Luau::Config config;

    StrictConfigResolver() {
        config.mode = Luau::Mode::Strict;
    }

    const Luau::Config& getConfig(
        const Luau::ModuleName& /*name*/,
        const Luau::TypeCheckLimits& /*limits*/
    ) const override {
        return config;
    }
};

struct TypeFunctionFinder : Luau::AstVisitor {
    bool found = false;
    Luau::Location location;

    bool visit(Luau::AstStatTypeFunction* node) override {
        if (!found) {
            found = true;
            location = node->location;
        }
        return false;
    }
};

struct CallFinder : Luau::AstVisitor {
    Luau::Location location;
    Luau::AstExprCall* call = nullptr;

    explicit CallFinder(const Luau::Location& at) : location(at) {}

    bool visit(Luau::AstExprCall* node) override {
        if (node->location == location) call = node;
        return true;
    }
};

// Luau drops the error of an argument of type `any` when one overload takes this number of arguments. When several do, it
// refuses the call. This resolves the call again and returns true when an overload has no other error.
bool takes_any_argument(const Luau::Frontend& frontend, const Luau::Module& module, const Luau::AstExprCall& call) {
    const Luau::TypeId* function = module.astTypes.find(call.func);
    if (!function) return false;
    Luau::TypeArena arena;
    Luau::InternalErrorReporter reporter;
    Luau::TypeCheckLimits check_limits;
    Luau::UnifierSharedState shared(&reporter);
    Luau::Normalizer normalizer(&arena, frontend.builtinTypes, Luau::NotNull{&shared}, Luau::SolverMode::New);
    Luau::TypeFunctionRuntime functions{Luau::NotNull{&reporter}, Luau::NotNull{&check_limits}};
    Luau::OverloadResolver resolver(frontend.builtinTypes, Luau::NotNull{&arena}, Luau::NotNull{&normalizer},
                                    Luau::NotNull{&functions}, Luau::NotNull{module.getModuleScope().get()},
                                    Luau::NotNull{&reporter}, Luau::NotNull{&check_limits}, call.location);
    // Match the overloaded call in Luau's TypeChecker2. The receiver supplies one value.
    // Keep one expression per source argument for diagnostics, even when the last one supplies a pack.
    std::vector<Luau::AstExpr*> arguments;
    Luau::TypePack types;
    if (call.self) {
        const auto* method = call.func->as<Luau::AstExprIndexName>();
        if (!method) return false;
        arguments.push_back(method->expr);
        if (const auto* type = module.astTypes.find(method->expr)) {
            types.head.push_back(*type);
        } else if (const auto* pack = module.astTypePacks.find(method->expr)) {
            const auto receiver = Luau::first(Luau::follow(*pack), /*ignoreHiddenVariadics=*/false);
            if (!receiver) return false;
            types.head.push_back(*receiver);
        } else {
            types.head.push_back(frontend.builtinTypes->anyType);
        }
    }
    for (std::size_t i = 0; i < call.args.size; ++i) {
        Luau::AstExpr* argument = call.args.data[i];
        arguments.push_back(argument);
        if (const auto* type = module.astTypes.find(argument)) {
            types.head.push_back(*type);
        } else if (i + 1 == call.args.size) {
            if (const auto* pack = module.astTypePacks.find(argument)) {
                auto [head, tail] = Luau::flatten(*pack);
                types.head.insert(types.head.end(), head.begin(), head.end());
                types.tail = tail;
            } else {
                types.tail = frontend.builtinTypes->anyTypePack;
            }
        } else {
            types.head.push_back(frontend.builtinTypes->anyType);
        }
    }
    const Luau::TypePackId given = arena.addTypePack(std::move(types));
    const Luau::OverloadResolution resolution = resolver.resolveOverload(*function, given, call.func->location, false);
    for (const auto& [overload, incompatible] : resolution.incompatibleOverloads) {
        const auto* reasons = Luau::get_if<Luau::SubtypingReasonings>(&incompatible);
        if (!reasons) continue;
        Luau::ErrorVec errors;
        for (const Luau::SubtypingReasoning& reason : *reasons)
            resolver.reportErrors(errors, overload, call.func->location, module.name, given, arguments, reason);
        if (errors.empty()) return true;
    }
    return false;
}

// The first error that the check of a piece reports.
const Luau::TypeError* first_error(Luau::Frontend& frontend, const Luau::CheckResult& result) {
    std::optional<Luau::Location> accepted;
    for (const Luau::TypeError& error : result.errors) {
        if (Luau::get<Luau::MultipleNonviableOverloads>(error)) {
            CallFinder finder(error.location);
            frontend.getSourceModule(kUiModuleName)->root->visit(&finder);
            if (finder.call && takes_any_argument(frontend, *frontend.moduleResolver.getModule(kUiModuleName), *finder.call)) {
                accepted = error.location;
                continue;
            }
        }
        // Luau adds the list of the overloads as a second error at the same place.
        if (accepted == error.location && Luau::get<Luau::ExtraInformation>(error)) continue;
        return &error;
    }
    return nullptr;
}

}  // namespace

UiCheckResult check_and_compile_ui_piece(
    std::string_view source,
    std::size_t max_source_bytes,
    std::string_view piece) {
    UiCheckResult out;

    // Analysis can create a VM too. Publish both process flags before
    // any frontend, sandbox or host module can observe them.
    static std::once_flag luau_flags;
    std::call_once(luau_flags, []() {
        DFFlag::LuauGcHeapShrinkFix.value = true;
        FInt::DebugLuauTypeFunctionRuntimeHeapLimit.value = kTypeFunctionHeapLimitBytes;
    });

    if (max_source_bytes > 0 && source.size() > max_source_bytes) {
        out.diagnostic.code = caliper_codes::kPieceUiParseError;
        out.diagnostic.message =
            "UI piece source exceeds maximum size of " +
            std::to_string(max_source_bytes) + " bytes (" +
            std::to_string(source.size()) + " bytes).";
        return out;
    }

    try {
        caliper_load::Span check{"luau.check", piece};
        InMemoryFileResolver file_resolver;
        file_resolver.sources.emplace(kUiModuleName, std::string(source));

        StrictConfigResolver config_resolver;

        Luau::FrontendOptions options;
        options.retainFullTypeGraphs = true;  // find_invalid_options reads the types
        options.runLintChecks = false;

        AnalysisLock analysis_lock;
        Luau::Frontend frontend(Luau::SolverMode::New, &file_resolver, &config_resolver, options);

        Luau::unfreeze(frontend.globals.globalTypes);
        Luau::registerBuiltinGlobals(frontend, frontend.globals);

        static constexpr const char* kForbiddenGlobals[] = {
            "os",
            "debug",
            "coroutine",
            "require",
            "print",
            "getfenv",
            "setfenv",
            "gcinfo",
            "newproxy",
        };
        for (const char* g : kForbiddenGlobals) {
            if (Luau::AstName name = frontend.globals.globalNames.names->get(g); name.value)
                frontend.globals.globalScope->bindings.erase(name);
        }

        const Luau::LoadDefinitionFileResult def_res = frontend.loadDefinitionFile(
            frontend.globals,
            frontend.globals.globalScope,
            kUiPieceDefinitions,
            "@caliper",
            /*captureComments=*/false);
        bool audio_defs_ok = true;
        if (caliper_audio::enabled()) {
            const Luau::LoadDefinitionFileResult audio_def_res = frontend.loadDefinitionFile(
                frontend.globals,
                frontend.globals.globalScope,
                kUiAudioDefinitions,
                "@caliper_audio",
                /*captureComments=*/false);
            audio_defs_ok = audio_def_res.success;
        }
        Luau::freeze(frontend.globals.globalTypes);

        if (!def_res.success || !audio_defs_ok) {
            out.diagnostic.code = caliper_codes::kPieceUiParseError;
            out.diagnostic.message = "Internal error loading built-in UI piece type definitions.";
            return out;
        }

        frontend.parse(kUiModuleName);
        if (const Luau::SourceModule* sm = frontend.getSourceModule(kUiModuleName)) {
            if (std::optional<Luau::Mode> mode = Luau::parseMode(sm->hotcomments); mode.has_value()) {
                if (*mode == Luau::Mode::NoCheck || *mode == Luau::Mode::Nonstrict) {
                    int line = 1;
                    int col = 1;
                    for (const Luau::HotComment& hc : sm->hotcomments) {
                        if (hc.header &&
                            (hc.content.find("nocheck") != std::string::npos ||
                             hc.content.find("nonstrict") != std::string::npos)) {
                            line = static_cast<int>(hc.location.begin.line) + 1;
                            col = static_cast<int>(hc.location.begin.column) + 1;
                            break;
                        }
                    }
                    out.diagnostic.code = caliper_codes::kPieceUiParseError;
                    out.diagnostic.message =
                        (*mode == Luau::Mode::NoCheck)
                            ? "Hotcomment --!nocheck is forbidden in UI pieces; strict mode is required."
                            : "Hotcomment --!nonstrict is forbidden in UI pieces; strict mode is required.";
                    out.diagnostic.line = line;
                    out.diagnostic.column = col;
                    return out;
                }
            }

            if (!sm->parseErrors.empty()) {
                const Luau::ParseError& err = sm->parseErrors.front();
                out.diagnostic.code = caliper_codes::kPieceUiParseError;
                out.diagnostic.message = err.getMessage();
                out.diagnostic.line = static_cast<int>(err.getLocation().begin.line) + 1;
                out.diagnostic.column = static_cast<int>(err.getLocation().begin.column) + 1;
                return out;
            }

            if (sm->root) {
                TypeFunctionFinder finder;
                sm->root->visit(&finder);
                if (finder.found) {
                    out.diagnostic.code = caliper_codes::kPieceUiParseError;
                    out.diagnostic.message =
                        "User-defined type function declarations are forbidden in UI pieces.";
                    out.diagnostic.line = static_cast<int>(finder.location.begin.line) + 1;
                    out.diagnostic.column = static_cast<int>(finder.location.begin.column) + 1;
                    return out;
                }
            }
        }

        const Luau::CheckResult check_res = frontend.check(kUiModuleName);

        if (const Luau::TypeError* first = first_error(frontend, check_res)) {
            const Luau::TypeError& err = *first;
            const bool is_syntax = Luau::get<Luau::SyntaxError>(err) != nullptr;
            out.diagnostic.code = is_syntax
                ? caliper_codes::kPieceUiParseError
                : caliper_codes::kPieceUiTypeError;
            out.diagnostic.message = Luau::toString(err);
            out.diagnostic.line = static_cast<int>(err.location.begin.line) + 1;
            out.diagnostic.column = static_cast<int>(err.location.begin.column) + 1;
            return out;
        }

        if (const Luau::SourceModule* sm = frontend.getSourceModule(kUiModuleName); sm && sm->root) {
            out.analysis = analyze_ui_piece_ast(sm->root);
            const Luau::ModulePtr module = frontend.moduleResolver.getModule(kUiModuleName);
            for (UiLintFinding& finding : find_invalid_options(sm->root, *module, frontend.globals.globalTypes))
                out.analysis.lint.push_back(std::move(finding));
            out.lint = out.analysis.lint;
        }
    } catch (const Luau::InternalCompilerError& e) {
        out.diagnostic.code = caliper_codes::kPieceUiTypeError;
        out.diagnostic.message = e.what();
        if (e.location.has_value()) {
            out.diagnostic.line = static_cast<int>(e.location->begin.line) + 1;
            out.diagnostic.column = static_cast<int>(e.location->begin.column) + 1;
        }
        return out;
    } catch (const std::exception& e) {
        out.diagnostic.code = caliper_codes::kPieceUiTypeError;
        out.diagnostic.message = e.what();
        return out;
    }

    caliper_load::Span compile{"luau.compile", piece};
    Luau::BytecodeBuilder bytecode_builder;
    Luau::CompileOptions compile_opts;
    compile_opts.optimizationLevel = 1;
    compile_opts.debugLevel = 1;
    Luau::ParseOptions parse_opts;

    try {
        Luau::compileOrThrow(bytecode_builder, std::string(source), compile_opts, parse_opts);
    } catch (const Luau::ParseErrors& e) {
        out.lint.clear();
        out.analysis = {};
        out.diagnostic.code = caliper_codes::kPieceUiParseError;
        if (!e.getErrors().empty()) {
            const Luau::ParseError& pe = e.getErrors().front();
            out.diagnostic.message = pe.getMessage();
            out.diagnostic.line = static_cast<int>(pe.getLocation().begin.line) + 1;
            out.diagnostic.column = static_cast<int>(pe.getLocation().begin.column) + 1;
        } else {
            out.diagnostic.message = e.what();
        }
        return out;
    } catch (const Luau::CompileError& e) {
        out.lint.clear();
        out.analysis = {};
        out.diagnostic.code = caliper_codes::kPieceUiParseError;
        out.diagnostic.message = e.what();
        out.diagnostic.line = static_cast<int>(e.getLocation().begin.line) + 1;
        out.diagnostic.column = static_cast<int>(e.getLocation().begin.column) + 1;
        return out;
    } catch (const std::exception& e) {
        out.lint.clear();
        out.analysis = {};
        out.diagnostic.code = caliper_codes::kPieceUiParseError;
        out.diagnostic.message = e.what();
        return out;
    }

    out.bytecode = bytecode_builder.getBytecode();
    return out;
}

}  // namespace caliper_ui
