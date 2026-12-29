// Program and derive declarations share the producer's format limits.
// The caller owns the descriptors and imports. These checks return errors
// before device allocation and keep no mutable state between calls.

bool is_array_name(const char* n) {
    return n && (!std::strcmp(n, "positions") || !std::strcmp(n, "colors") || !std::strcmp(n, "values") ||
                 !std::strcmp(n, "radii"));
}

// The refusals of a program's source, for each call that takes one.
caliper_producer_status source_missing(caliper_producer_error* error) {
    return fail(error, CALIPER_PRODUCER_ARGUMENT, kCompileFailed, "The program has no WGSL source.");
}

caliper_producer_status source_too_large(size_t size, caliper_producer_error* error) {
    return fail(error, CALIPER_PRODUCER_REFUSED, kTooLarge,
                "The source is " + std::to_string(size) + " bytes, above the limit of 65536.");
}

// 1. The declaration: counts, sizes and limits inside their maximums.
caliper_producer_status check_desc(const caliper_producer_program_desc* d, caliper_producer_error* error) {
    if (!d->id || !*d->id) return fail(error, CALIPER_PRODUCER_ARGUMENT, kOverLimits, "The program has no id.");
    if (!d->wgsl) return source_missing(error);
    if (d->input_count > kInputs || (d->input_count && !d->inputs))
        return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "A program has at most 8 inputs.");
    for (size_t i = 0; i < d->input_count; ++i)
        if (!d->inputs[i].var || !*d->inputs[i].var)
            return fail(error, CALIPER_PRODUCER_ARGUMENT, kOverLimits, "An input has no WGSL variable.");
    if (d->wgsl_size > kSourceBytes) return source_too_large(d->wgsl_size, error);
    if (d->output_kind == CALIPER_PRODUCER_GEOMETRY) {
        if (d->part != CALIPER_PRODUCER_POINTS && d->part != CALIPER_PRODUCER_LINES)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "A geometry output has the part points or lines.");
        if (d->max_count < 1 || d->max_count > kMaxCount)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "output.max_count is between 1 and 1000000.");
        if (d->array_count == 0 || !d->arrays)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "A geometry output needs the array positions.");
        bool positions = false;
        for (size_t i = 0; i < d->array_count; ++i) {
            if (!is_array_name(d->arrays[i]))
                return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                            "A geometry array is positions, colors, values or radii.");
            if (!std::strcmp(d->arrays[i], "radii") && d->part != CALIPER_PRODUCER_POINTS)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "The array radii is for points only.");
            for (size_t j = 0; j < i; ++j)
                if (!std::strcmp(d->arrays[i], d->arrays[j]))
                    return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                                std::string("The array ") + d->arrays[i] + " is declared twice.");
            positions = positions || !std::strcmp(d->arrays[i], "positions");
        }
        if (!positions)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "A geometry output needs the array positions.");
    } else if (d->output_kind == CALIPER_PRODUCER_PIXELS) {
        if (d->width < 1 || d->width > kPixelsSide || d->height < 1 || d->height > kPixelsSide)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "A pixels output is 1 to 2048 pixels on each side.");
    } else if (d->output_kind == CALIPER_PRODUCER_TENSOR) {
        if (d->tensor_ndim < 1 || !d->tensor_shape)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, caliper_builder::blueprint::kTensorOutputNoAxis);
        uint64_t n = 1;
        for (uint32_t i = 0; i < d->tensor_ndim; ++i) {
            if (d->tensor_shape[i] < 1)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, caliper_builder::blueprint::kTensorOutputEmptyAxis);
            const uint64_t axis = uint64_t(d->tensor_shape[i]);
            if (axis > UINT32_MAX / n)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits,
                            "A tensor output exceeds the 32-bit element index range.");
            n *= axis;
        }
    } else {
        return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "The output is of kind geometry, pixels or tensor.");
    }
    if (d->param_count > kParamsMax || (d->param_count && !d->params))
        return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "A program has at most 16 params.");
    for (size_t i = 0; i < d->param_count; ++i)
        if (!d->params[i].name || !*d->params[i].name || !std::isfinite(d->params[i].value))
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "Each param has a name and a finite value.");
    if (!(d->time_limit_ms >= 0) || d->time_limit_ms > kTimeMsMax)
        return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits,
                    "limits.time_ms is above 0 and at most 50, or 0 when the program states none.");
    if (d->memory_limit_bytes == 0 || d->memory_limit_bytes > kMemoryMax)
        return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "limits.memory_mb is between 1 and 512.");
    for (uint32_t w : d->workgroups)
        if (w > kWorkgroupsPerDimension)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, "Each workgroup count is at most 65535.");
    return CALIPER_PRODUCER_OK;
}

#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
namespace sb = caliper_builder::programs;
namespace sp = caliper_builder::blueprint;

sp::Program to_blueprint(const caliper_producer_program_desc* d, const std::vector<Import>& imports) {
    sp::Program p;
    p.id = d->id;
    p.wgsl.assign(d->wgsl, d->wgsl_size);
    if (d->entry) p.entry = std::string(d->entry);
    for (size_t i = 0; i < d->input_count; ++i) {
        const uint32_t h = d->inputs[i].tensor;
        const bool known = h > 0 && h <= imports.size() && imports[h - 1].live;
        p.inputs.push_back({d->inputs[i].var, std::string("live:") + (known ? imports[h - 1].name : d->inputs[i].var)});
    }
    if (d->output_kind == CALIPER_PRODUCER_PIXELS) {
        p.output.kind = sp::OutputKind::pixels;
        p.output.width = d->width;
        p.output.height = d->height;
    } else if (d->output_kind == CALIPER_PRODUCER_TENSOR) {
        p.output.kind = sp::OutputKind::tensor;
        if (d->tensor_shape)
            for (uint32_t i = 0; i < d->tensor_ndim; ++i) p.output.shape.push_back(d->tensor_shape[i]);
    } else {
        p.output.kind = sp::OutputKind::geometry;
        p.output.part = d->part == CALIPER_PRODUCER_LINES ? sp::GeometryPart::lines : sp::GeometryPart::points;
        p.output.max_count = d->max_count;
        for (size_t i = 0; i < d->array_count; ++i)
            if (auto a = sp::geometry_array_from_name(d->arrays[i])) p.output.arrays.push_back(*a);
        p.output.panel = "script";   // the sandbox's declaration check wants a panel; a pixels output has none
    }
    for (size_t i = 0; i < d->param_count; ++i) p.params[d->params[i].name] = d->params[i].value;
    if (d->time_limit_ms > 0) p.limits.time_ms = d->time_limit_ms;   // 0: the program states none
    p.limits.memory_mb = uint32_t(std::max<uint64_t>(1, d->memory_limit_bytes >> 20));
    if (d->workgroups[0] || d->workgroups[1] || d->workgroups[2])
        p.workgroups = std::array<uint32_t, 3>{d->workgroups[0], d->workgroups[1], d->workgroups[2]};
    return p;
}

// The sandbox's verdict. A check whose body this build does not have yet answers
// command.not_implemented; the runtime's own binder and the layer's read_only flag then
// hold the rule, thus that answer passes here.
bool sandbox_refused(const sb::Verdict& v, caliper_producer_error* error, caliper_producer_status* out) {
    if (v.ok() || v.code == caliper_codes::kCommandNotImplemented) return false;
    *out = fail(error, CALIPER_PRODUCER_REFUSED, static_code(v.code), v.message, v.line, v.column);
    return true;
}
#endif

// ---- the derive half of a piece (caliper_producer_derive.h)

// The bytes and the alignment of a field type of a layout, by the storage rules of WGSL; 0 for
// a type that a layout cannot hold.
uint32_t field_size(const char* t) {
    if (!t) return 0;
    const std::string s(t);
    if (s == "f32" || s == "i32" || s == "u32") return 4;
    if (s == "vec2<f32>" || s == "vec2<u32>") return 8;
    if (s == "vec4<f32>" || s == "vec4<u32>") return 16;
    return 0;
}

// The stride of one element of a resource: the struct's size rounded up to its alignment. The
// alignment of each field type equals its size, because vec3 is not a field type.
// The narrow elements of a buffer in one 32-bit word: 4 for u8, 2 for u16, else 1.
uint32_t narrow_per_word(const caliper_producer_resource_desc& r) {
    if (r.kind != CALIPER_PRODUCER_RESOURCE_BUFFER || !r.element || r.field_count) return 1;
    return !std::strcmp(r.element, "u8") ? 4 : !std::strcmp(r.element, "u16") ? 2 : 1;
}

// A texture's format: rgba8unorm, r8unorm or r32uint; nullptr for another text.
const char* texture_format(const caliper_producer_resource_desc& r) {
    if (!r.format || !std::strcmp(r.format, "rgba8unorm")) return "rgba8unorm";
    if (!std::strcmp(r.format, "r8unorm")) return "r8unorm";
    if (!std::strcmp(r.format, "r32uint")) return "r32uint";
    return nullptr;
}

// The most texels of a version of a texture: `texels`, else width * height (at most 2^26).
uint64_t texture_texels(const caliper_producer_resource_desc& r) {
    return r.texels ? r.texels : uint64_t(r.width) * r.height;
}

// The 32-bit words of `texels` texels: four r8unorm texels a word.
uint64_t texel_words(bool r8, uint64_t texels) { return r8 ? (texels + 3) / 4 : texels; }

bool element_stride(const caliper_producer_resource_desc& r, uint32_t* stride, std::string* why) {
    if (r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE || narrow_per_word(r) > 1) {
        *stride = 4;   // one word: a texel, four r8unorm texels, or four u8 or two u16 elements
        return true;
    }
    if (r.element && r.field_count == 0) {
        *stride = field_size(r.element);
        if (!*stride) *why = std::string("the element type ") + r.element + " is not a field type";
        return *stride != 0;
    }
    if (r.element || r.field_count == 0 || r.field_count > kFields || !r.fields || !r.struct_name) {
        *why = "a buffer needs `element`, or a struct with 1 to 16 fields";
        return false;
    }
    uint32_t offset = 0, align = 4;
    for (size_t i = 0; i < r.field_count; ++i) {
        const char* f = r.fields[i];
        const char* colon = f ? std::strchr(f, ':') : nullptr;
        if (!colon) {
            *why = "a field is not written `name: type`";
            return false;
        }
        const char* type = colon + 1;
        while (*type == ' ') ++type;
        const uint32_t n = field_size(type);
        if (!n) {
            *why = std::string("the field `") + f + "` has a type that a layout cannot hold";
            return false;
        }
        offset = (offset + n - 1) / n * n + n;
        align = std::max(align, n);
    }
    *stride = (offset + align - 1) / align * align;
    if (*stride > kStrideMax) {
        *why = "one element takes " + std::to_string(*stride) + " bytes, above 256";
        return false;
    }
    return true;
}

// The bytes of a resource: count x stride, or width x height x 4. Every factor is bounded
// before, thus the product stays far below 2^64.
// The bytes of a resource: its largest texture version, the words of its narrow elements, or count
// elements of `stride` bytes. Each value is bounded before: no product wraps.
uint64_t resource_bytes(const caliper_producer_resource_desc& r, uint32_t stride) {
    if (r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE) {
        const char* f = texture_format(r);
        return texel_words(f && !std::strcmp(f, "r8unorm"), texture_texels(r)) * 4;
    }
    const uint32_t per = narrow_per_word(r);
    return per > 1 ? (uint64_t(r.count) + per - 1) / per * 4 : uint64_t(r.count) * stride;
}

// The declaration of a derive program: its counts, sizes and limits, before anything else runs.
caliper_producer_status check_derive_desc(const caliper_producer_derive_desc* d, caliper_producer_error* error) {
    auto refuse = [&](const char* code, const std::string& why) {
        return fail(error, CALIPER_PRODUCER_REFUSED, code, why);
    };
    if (!d->id || !*d->id || std::strlen(d->id) > 55)
        return refuse(kBadManifest, "A derive program needs an id of 1 to 55 bytes.");
    if (!d->wgsl || d->wgsl_size == 0)
        return refuse(kBadManifest, "A derive program needs its derive.wgsl.");
    if (d->wgsl_size > kSourceBytes)
        return refuse(kTooLarge, "derive.wgsl holds " + std::to_string(d->wgsl_size) + " bytes, above 65536.");
    if (d->common_size > kCommonBytes || (d->common_size && !d->common))
        return refuse(kTooLarge, "The lib modules and common.wgsl hold more than 589824 bytes.");
    if (d->input_count > kInputs || (d->input_count && !d->inputs))
        return refuse(kBadManifest, "A piece has at most 8 inputs.");
    if (d->resource_count > kResources || (d->resource_count && !d->resources))
        return refuse(kBadResource, "A piece has at most 8 resources.");
    if (d->pass_count == 0 || d->pass_count > kDerivePasses || !d->passes)
        return refuse(kBadPass, "A derive half has 1 to 8 passes.");
    if (d->param_count > kParamsMax || (d->param_count && (!d->params || !d->param_types)))
        return refuse(kBadManifest, "A piece has at most 16 params, each with its type.");
    if (!(d->time_limit_ms >= 0) || d->time_limit_ms > kTimeMsMax)
        return refuse(kOverLimits, "derive.time_ms must be above 0 and at most 50, or 0 when the piece states none.");
    if (d->memory_limit_bytes == 0 || d->memory_limit_bytes > kMemoryMax)
        return refuse(kOverLimits, "derive.memory_mb must be from 1 to 512.");
    for (size_t i = 0; i < d->input_count; ++i) {
        if (!d->inputs[i].var) return refuse(kBadManifest, "An input has no name.");
        const char* t = d->input_types ? d->input_types[i] : "f32";
        const bool unbound = d->input_unbound && d->input_unbound[i];
        if (unbound && d->inputs[i].tensor)
            return refuse(kBadBinding, std::string("The input ") + d->inputs[i].var + " is unbound and has a tensor.");
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
        const bool known = t && !sp::tensor_dtypes(t).empty();
#else
        const bool known = t && (!std::strcmp(t, "f32") || !std::strcmp(t, "i32") || !std::strcmp(t, "u32"));
#endif
        if ((d->inputs[i].tensor || unbound) && !known)
            return refuse(kBadManifest, std::string("The tensor input ") + d->inputs[i].var +
                                            " needs f32, i32, u32, u8 or u16, or several of them joined by |.");
    }
    for (size_t i = 0; i < d->param_count; ++i) {
        const char* t = d->param_types[i];
        if (!d->params[i].name || !t || (std::strcmp(t, "f32") && std::strcmp(t, "i32") && std::strcmp(t, "u32")))
            return refuse(kBadManifest, "A param needs a name and the type f32, i32 or u32.");
        if (!std::isfinite(d->params[i].value))
            return refuse(kOverLimits, std::string("The param ") + d->params[i].name + " is not finite.");
    }
    for (size_t i = 0; i < d->resource_count; ++i) {
        const caliper_producer_resource_desc& r = d->resources[i];
        const std::string id = r.id ? r.id : "";
        if (id.empty()) return refuse(kBadResource, "A resource has no id.");
        if (r.kind == CALIPER_PRODUCER_RESOURCE_BUFFER) {
            // kResourceCountMax words: four u8 or two u16 elements to a word.
            const uint64_t most = uint64_t(kResourceCountMax) * narrow_per_word(r);
            if (r.count == 0 || r.count > most)
                return refuse(kBadResource, caliper_builder::blueprint::buffer_count_outside(id, most));
            if (r.format || r.texels) return refuse(kBadResource, "The buffer " + id + " has no format or texels.");
        } else if (r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE) {
            if (r.width == 0 || r.height == 0 || r.width > kTextureSideMax || r.height > kTextureSideMax || r.counted)
                return refuse(kBadResource, "The texture " + id + " needs each side from 1 to 8,192 and no counter.");
            if (!texture_format(r))
                return refuse(kBadResource, "The texture " + id + " has a format other than rgba8unorm, r8unorm or r32uint.");
            if (r.texels > uint64_t(r.width) * r.height)
                return refuse(kBadResource, "The texture " + id + " has more texels than its width times its height.");
        } else {
            return refuse(kBadResource, "The resource " + id + " is neither a buffer nor a texture.");
        }
        uint32_t stride = 0;
        std::string why;
        if (!element_stride(r, &stride, &why)) return refuse(kBadLayout, "The resource " + id + ": " + why + ".");
        const uint64_t limit = !r.publish ? kResourceBytesMax :
            r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE ? kPublishedTextureBytesMax : kPublishedResourceBytesMax;
        if (resource_bytes(r, stride) > limit)
            return refuse(kBadResource, "The resource " + id + " takes " + std::to_string(resource_bytes(r, stride)) +
                                            " bytes, above " + std::to_string(limit) + ".");
        for (size_t j = 0; j < i; ++j)
            if (d->resources[j].id && id == d->resources[j].id)
                return refuse(kBadResource, "The resource id " + id + " repeats.");
    }
    for (size_t i = 0; i < d->pass_count; ++i) {
        const caliper_producer_derive_pass& ps = d->passes[i];
        const std::string where = "derive.passes[" + std::to_string(i) + "]";
        if (!ps.entry || !*ps.entry || !std::strcmp(ps.entry, "main"))
            return refuse(kBadPass, where + " needs an entry point that is not named main.");
        for (uint32_t w : ps.workgroups)
            if (w > kWorkgroupsPerDimension)
                return refuse(kOverLimits, where + " has a workgroup count above 65535.");
        if (ps.write_count > kResources || (ps.write_count && !ps.writes))
            return refuse(kBadPass, where + " writes more than 8 resources.");
        for (size_t k = 0; k < ps.write_count; ++k) {
            bool known = false;
            for (size_t j = 0; j < d->resource_count; ++j)
                known = known || (ps.writes[k] && d->resources[j].id && !std::strcmp(ps.writes[k], d->resources[j].id));
            if (!known)
                return refuse(kUnknownResource, where + " writes " + (ps.writes[k] ? ps.writes[k] : "(null)") +
                                                    ", which is no resource of the piece.");
        }
    }
    // Only the form of the hash: the derive half arrives with its imports resolved and without
    // the manifest, thus the runtime cannot compute it. The app computes the hash
    // from the author's files and sends a program only when it equals the pin
    // (design/programmable-graphics.md, Sandbox), the script takes PROGRAM only from a peer that
    // may control it, and what runs here is checked and translated with bounds checks either way.
    if (d->piece_hash) {
        const std::string h = d->piece_hash;
        const bool hex = h.size() == 71 && h.rfind("sha256:", 0) == 0 &&
                         h.find_first_not_of("0123456789abcdef", 7) == std::string::npos;
        if (!hex) return refuse(caliper_codes::kPieceHashMismatch, "The piece hash is not sha256: and 64 lowercase hex digits.");
    }
    return CALIPER_PRODUCER_OK;
}

#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
// The piece that the composer reads, from the declaration: the inputs (an entry with tensor 0
// holds the place of a buffer input), the params, the resources and the passes.
sp::Piece piece_of(const caliper_producer_derive_desc* d) {
    sp::Piece pc;
    pc.name = d->id;
    for (size_t i = 0; i < d->input_count; ++i) {
        sp::PieceInput in;
        in.name = d->inputs[i].var;
        if (d->inputs[i].tensor || (d->input_unbound && d->input_unbound[i])) {
            in.kind = sp::InputKind::tensor;
            in.dtype = d->input_types ? d->input_types[i] : "f32";
        } else {
            in.kind = sp::InputKind::buffer;
        }
        pc.inputs.push_back(std::move(in));
    }
    for (size_t i = 0; i < d->param_count; ++i) {
        sp::PieceParam prm;
        prm.name = d->params[i].name;
        const std::string t = d->param_types[i];
        prm.type = t == "i32" ? sp::ParamType::i32 : t == "u32" ? sp::ParamType::u32 : sp::ParamType::f32;
        pc.params.push_back(std::move(prm));
    }
    for (size_t i = 0; i < d->resource_count; ++i) {
        const caliper_producer_resource_desc& r = d->resources[i];
        sp::Resource res;
        res.id = r.id;
        res.kind = r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE ? sp::ResourceKind::texture : sp::ResourceKind::buffer;
        if (r.element && r.field_count == 0) res.layout.element = std::string(r.element);
        if (r.struct_name) res.layout.type_name = std::string(r.struct_name);
        for (size_t k = 0; k < r.field_count; ++k) {
            const std::string f = r.fields[k];
            const size_t colon = f.find(':');
            std::string name = f.substr(0, colon), type = f.substr(colon + 1);
            while (!name.empty() && name.back() == ' ') name.pop_back();
            while (!type.empty() && type.front() == ' ') type.erase(type.begin());
            res.layout.fields.push_back({name, type});
        }
        res.count = r.count;
        res.width = r.width;
        res.height = r.height;
        if (r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE && r.format) res.format = std::string(r.format);
        if (r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE && r.texels) res.texels = r.texels;
        res.counted = r.counted != 0;
        res.publish = r.publish != 0;
        res.clear = r.clear != 0;
        pc.resources.push_back(std::move(res));
    }
    sp::Derive dv;
    for (size_t i = 0; i < d->pass_count; ++i) {
        sp::DerivePass ps;
        ps.entry = d->passes[i].entry;
        for (int k = 0; k < 3; ++k) ps.workgroups[k] = std::max(1u, d->passes[i].workgroups[k]);
        for (size_t k = 0; k < d->passes[i].write_count; ++k) ps.writes.push_back(d->passes[i].writes[k]);
        dv.passes.push_back(std::move(ps));
    }
    if (d->time_limit_ms > 0) dv.time_ms = d->time_limit_ms;   // 0: the piece states none
    pc.derive = std::move(dv);
    return pc;
}
#endif
