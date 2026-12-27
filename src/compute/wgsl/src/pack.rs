//! The four packing functions of WGSL in the module that the MSL and SPIR-V writers get.
//!
//! WGSL, Data Packing Built-in Functions, gives the bits of each component as a formula, for
//! example `floor(0.5 + 127 * clamp(e, -1, 1))`, and requires the correct result. The writers of
//! Naga 31.0.1 use a device function in its place: `PackSnorm4x8` and its siblings in SPIR-V, and
//! `metal::pack_float_to_snorm4x8` and its siblings in MSL. SPIR-V leaves the direction for an
//! exact half to the device. The NVIDIA driver selects the even number for all four functions,
//! and Metal gives 0xc0 for -0.5, where WGSL gives 0xc1. `with_formulas` adds the formula to the
//! module as a function and calls it. The CUDA prelude holds the same formula.
//!
//! Remove this file when both writers of the pinned Naga give the result of WGSL. The program
//! `defined.packs` of tests/commands/wgsl_host then agrees on Vulkan and Metal without it.
//! The developer-time driver (tools/shaders/naga-driver) includes this file too.

use naga::{Block, Expression, Function, Handle, MathFunction, Module, Range, Statement};

// The formulas, one function for each entry of FUNCTIONS in the same order.
const FORMULAS: &str = "
fn packed_4x8snorm(e: vec4<f32>) -> u32 {
    let n = vec4<u32>(vec4<i32>(floor(0.5 + 127.0 * clamp(e, vec4<f32>(-1.0), vec4<f32>(1.0))))) & vec4<u32>(0xffu);
    return n.x | (n.y << 8u) | (n.z << 16u) | (n.w << 24u);
}
fn packed_4x8unorm(e: vec4<f32>) -> u32 {
    let n = vec4<u32>(floor(0.5 + 255.0 * clamp(e, vec4<f32>(0.0), vec4<f32>(1.0))));
    return n.x | (n.y << 8u) | (n.z << 16u) | (n.w << 24u);
}
fn packed_2x16snorm(e: vec2<f32>) -> u32 {
    let n = vec2<u32>(vec2<i32>(floor(0.5 + 32767.0 * clamp(e, vec2<f32>(-1.0), vec2<f32>(1.0))))) & vec2<u32>(0xffffu);
    return n.x | (n.y << 16u);
}
fn packed_2x16unorm(e: vec2<f32>) -> u32 {
    let n = vec2<u32>(floor(0.5 + 65535.0 * clamp(e, vec2<f32>(0.0), vec2<f32>(1.0))));
    return n.x | (n.y << 16u);
}
";
const FUNCTIONS: [MathFunction; 4] =
    [MathFunction::Pack4x8snorm, MathFunction::Pack4x8unorm, MathFunction::Pack2x16snorm, MathFunction::Pack2x16unorm];

// The formula that an expression needs, as an index of FUNCTIONS, and its argument.
fn packing(expression: &Expression) -> Option<(usize, Handle<Expression>)> {
    let Expression::Math { fun, arg, .. } = expression else { return None };
    FUNCTIONS.iter().position(|f| f == fun).map(|i| (i, *arg))
}

/// The module with a call of its formula in place of each packing function, or None for a module
/// that packs nothing. The result needs its own validation.
pub fn with_formulas(module: &Module) -> Option<Module> {
    let functions = module.functions.iter().map(|(_, f)| f);
    let used = functions
        .chain(module.entry_points.iter().map(|entry| &entry.function))
        .any(|f| f.expressions.iter().any(|(_, e)| packing(e).is_some()));
    if !used {
        return None;
    }

    // A function can only call one before it in the arena, thus the formulas come first and
    // each other function gets a later handle.
    let mut module = module.clone();
    let mut old = module.functions.take();
    let source = naga::front::wgsl::parse_str(FORMULAS).expect("the packing formulas are WGSL");
    let types: Vec<_> = source.types.iter().map(|(_, ty)| module.types.insert(ty.clone(), Default::default())).collect();
    let formulas: Vec<_> = source
        .functions
        .iter()
        .map(|(_, formula)| {
            let mut formula = formula.clone();
            for argument in &mut formula.arguments {
                argument.ty = types[argument.ty.index()];
            }
            if let Some(result) = &mut formula.result {
                result.ty = types[result.ty.index()];
            }
            for (_, expression) in formula.expressions.iter_mut() {
                if let Expression::Compose { ty, .. } | Expression::ZeroValue(ty) = expression {
                    *ty = types[ty.index()];
                }
            }
            module.functions.append(formula, Default::default())
        })
        .collect();
    let mut moved = vec![];
    for (_, mut function, span) in old.drain() {
        rewrite(&mut function, &formulas, &moved);
        moved.push(module.functions.append(function, span));
    }
    for entry in &mut module.entry_points {
        rewrite(&mut entry.function, &formulas, &moved);
    }
    naga::compact::compact(&mut module, naga::compact::KeepUnused::No); // Drops the other formulas.
    Some(module)
}

// `moved` holds the new handle of each function that this one can call.
fn rewrite(function: &mut Function, formulas: &[Handle<Function>], moved: &[Handle<Function>]) {
    let mut arguments = vec![None; function.expressions.len()];
    for (handle, expression) in function.expressions.iter_mut() {
        if let Some((formula, argument)) = packing(expression) {
            arguments[handle.index()] = Some((formulas[formula], argument));
            *expression = Expression::CallResult(formulas[formula]);
        } else if let Expression::CallResult(callee) = expression {
            *callee = moved[callee.index()];
        }
    }
    calls(&mut function.body, &arguments, moved);
}

// The result of a call comes from a statement of its own and never from an Emit. Thus the call
// divides the range of the Emit that held the packing expression.
fn calls(block: &mut Block, arguments: &[Option<(Handle<Function>, Handle<Expression>)>], moved: &[Handle<Function>]) {
    for (mut statement, span) in std::mem::take(block).span_into_iter() {
        match &mut statement {
            Statement::Emit(range) => {
                let mut rest: Option<(Handle<Expression>, Handle<Expression>)> = None;
                for handle in range.clone() {
                    let Some((function, argument)) = arguments[handle.index()] else {
                        rest = Some((rest.map_or(handle, |(first, _)| first), handle));
                        continue;
                    };
                    if let Some((first, last)) = rest.take() {
                        block.push(Statement::Emit(Range::new_from_bounds(first, last)), span);
                    }
                    let call = Statement::Call { function, arguments: vec![argument], result: Some(handle) };
                    block.push(call, span);
                }
                let Some((first, last)) = rest else { continue };
                *range = Range::new_from_bounds(first, last);
            }
            Statement::Call { function, .. } => *function = moved[function.index()],
            Statement::Block(inner) => calls(inner, arguments, moved),
            Statement::If { accept, reject, .. } => {
                calls(accept, arguments, moved);
                calls(reject, arguments, moved);
            }
            Statement::Switch { cases, .. } => {
                for case in cases {
                    calls(&mut case.body, arguments, moved);
                }
            }
            Statement::Loop { body, continuing, .. } => {
                calls(body, arguments, moved);
                calls(continuing, arguments, moved);
            }
            _ => {}
        }
        block.push(statement, span);
    }
}
