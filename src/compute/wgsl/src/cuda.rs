//! One compute entry from an immutable Naga module. A writer owns all output
//! and diagnostic state for one call. The prelude alone handles addresses.
//! Unsupported operations fail the translation at their WGSL source span.

use naga::{
    proc::TypeResolution,
    valid::{FunctionInfo, TypeFlags},
    *,
};
use std::{
    cell::{Cell, RefCell},
    collections::BTreeSet,
    fmt::Write,
};

type Result<T> = std::result::Result<T, String>;
type Expr = Handle<Expression>;

// The limits of WGSL, in bytes: the variables of one function, the private
// variables of one entry, and the workgroup variables of one entry.
const FUNCTION_BYTES: u64 = 8192;
const PRIVATE_BYTES: u64 = 8192;
const WORKGROUP_BYTES: u64 = 16384;

pub(super) fn write(module: &super::Module, name: &str) -> std::result::Result<Vec<u8>, super::Failure> {
    let index = module
        .module
        .entry_points
        .iter()
        .position(|e| e.name == name && e.stage == ShaderStage::Compute)
        .ok_or_else(|| super::Failure::new(super::STATUS_ARGUMENT, "The compute entry does not exist."))?;
    let mut writer = Writer {
        module: &module.module,
        span: Span::UNDEFINED,
        out: String::new(),
        calls: BTreeSet::new(),
        reads: RefCell::default(),
        carried: BTreeSet::new(),
        bytes: Cell::new(0),
    };
    writer.kernel(module, index).map_err(|message| {
        let mut error = super::Failure::new(super::STATUS_TRANSLATION, format!("CUDA: {message}"));
        if writer.span.is_defined() {
            error.location = Some(writer.span.location(&module.source));
        }
        error
    })?;
    Ok(writer.out.into_bytes())
}

struct Writer<'a> {
    module: &'a Module,
    span: Span,
    out: String,
    calls: BTreeSet<Handle<Function>>,
    reads: RefCell<BTreeSet<Expr>>, // The named values that the text reads.
    carried: BTreeSet<Expr>,        // The values that a loop declares before its body.
    bytes: Cell<u64>,               // The variables and array values of the open function.
}

struct Scope<'a> {
    function: &'a Function,
    info: &'a FunctionInfo,
}

fn unsupported<T>(item: impl std::fmt::Debug) -> Result<T> {
    Err(format!("Unsupported compute operation {item:?}."))
}

fn within(item: &str, bytes: u64, limit: u64) -> Result<()> {
    if bytes > limit {
        return Err(format!("{item} exceed {limit} bytes."));
    }
    Ok(())
}

fn scalar(s: Scalar) -> Result<&'static str> {
    match (s.kind, s.width) {
        (ScalarKind::Float, 4) => Ok("f32"),
        (ScalarKind::Sint, 4) => Ok("i32"),
        (ScalarKind::Uint, 4) => Ok("u32"),
        (ScalarKind::Bool, _) => Ok("bool"),
        _ => unsupported(s),
    }
}

fn buffer(space: AddressSpace) -> Option<&'static str> {
    match space {
        AddressSpace::Uniform => Some("Input"),
        AddressSpace::Storage { access } if access.contains(StorageAccess::STORE) => Some("Output"),
        AddressSpace::Storage { .. } => Some("Input"),
        _ => None,
    }
}

fn member(inner: &TypeInner, base: &str, index: u32) -> String {
    match inner {
        TypeInner::Struct { .. } => format!("{base}.m{index}"),
        _ => format!("{base}.at({index}u)"),
    }
}

// The values that a block names, without the values of a nested block.
fn named(block: &Block) -> Vec<Expr> {
    let mut values = vec![];
    for statement in block.iter() {
        match statement {
            Statement::Emit(range) => values.extend(range.clone()),
            Statement::Call { result: Some(e), .. }
            | Statement::Atomic { result: Some(e), .. }
            | Statement::WorkGroupUniformLoad { result: e, .. } => values.push(*e),
            _ => {}
        }
    }
    values
}

impl<'a> Writer<'a> {
    fn ty(&self, h: Handle<Type>) -> Result<String> {
        match &self.module.types[h].inner {
            TypeInner::Struct { .. } => Ok(format!("S{}", h.index())),
            other => self.type_name(other),
        }
    }

    fn type_name(&self, t: &TypeInner) -> Result<String> {
        Ok(match t {
            TypeInner::Scalar(s) | TypeInner::Atomic(s) => scalar(*s)?.into(),
            TypeInner::Vector { size, scalar: s } => format!("V<{}, {}>", scalar(*s)?, *size as u8),
            TypeInner::Matrix { columns, rows, scalar: s } if *s == Scalar::F32 => {
                format!("M<{}, {}>", *columns as u8, *rows as u8)
            }
            TypeInner::Array { base, size: ArraySize::Constant(n), stride } => {
                format!("A<{}, {n}, {stride}>", self.ty(*base)?)
            }
            TypeInner::Pointer { base, space } => match buffer(*space) {
                Some(b) => format!("Location<{b}>"),
                None => format!("Ref<{}>", self.ty(*base)?),
            },
            _ => return unsupported(t),
        })
    }

    fn resolved(&self, s: &Scope<'a>, e: Expr) -> &'a TypeInner {
        s.info[e].ty.inner_with(&self.module.types)
    }

    fn value_type(&self, s: &Scope, e: Expr) -> Result<String> {
        match &s.info[e].ty {
            TypeResolution::Handle(h) => self.ty(*h),
            TypeResolution::Value(t) => self.type_name(t),
        }
    }

    // A struct with a runtime tail can only occur behind a binding. For all
    // other structs, WGSL offsets apply to memory, never to the local value.
    fn structs(&mut self, info: &valid::ModuleInfo) -> Result<()> {
        for (h, t) in self.module.types.iter() {
            let TypeInner::Struct { members, .. } = &t.inner else { continue };
            if !info[h].contains(TypeFlags::SIZED) {
                continue;
            }
            self.span = self.module.types.get_span(h);
            let name = self.ty(h)?;
            writeln!(self.out, "struct {name} {{").unwrap();
            let mut loads = vec![];
            let mut stores = String::new();
            for (i, m) in members.iter().enumerate() {
                let ty = self.ty(m.ty)?;
                writeln!(self.out, "    {ty} m{i};").unwrap();
                if info[h].contains(TypeFlags::HOST_SHAREABLE) {
                    let p = format!("field(p, {}u)", m.offset);
                    loads.push(format!("Mem<{ty}>::get(b, {p})"));
                    writeln!(stores, "        Mem<{ty}>::put(b, {p}, v.m{i});").unwrap();
                }
            }
            if !loads.is_empty() {
                writeln!(self.out, "    static FN {name} get(Input b, Place p) {{ return {{{}}}; }}", loads.join(", "))
                    .unwrap();
                writeln!(self.out, "    static FN void put(Output b, Place p, {name} v) {{\n{stores}    }}").unwrap();
            }
            self.out.push_str("};\n");
        }
        Ok(())
    }

    fn constant(&self, arena: &Arena<Expression>, e: Expr) -> Result<String> {
        Ok(match &arena[e] {
            Expression::Literal(l) => match l {
                Literal::F32(v) => format!("bits<f32>(0x{:08x}u)", v.to_bits()),
                Literal::U32(v) => format!("{v}u"),
                Literal::I32(v) => format!("i32({}u)", *v as u32),
                Literal::Bool(v) => v.to_string(),
                _ => return unsupported(l),
            },
            Expression::Constant(c) => {
                self.constant(&self.module.global_expressions, self.module.constants[*c].init)?
            }
            Expression::ZeroValue(t) => format!("{}{{}}", self.ty(*t)?),
            Expression::Splat { size, value } => format!("splat<{}>({})", *size as u8, self.constant(arena, *value)?),
            Expression::Compose { ty, components } => {
                let parts = components.iter().map(|&x| self.constant(arena, x)).collect::<Result<Vec<_>>>()?;
                self.compose(*ty, parts)?
            }
            other => return unsupported(other),
        })
    }

    fn compose(&self, ty: Handle<Type>, parts: Vec<String>) -> Result<String> {
        let args = parts.join(", ");
        let ty_name = self.ty(ty)?;
        Ok(match self.module.types[ty].inner {
            TypeInner::Vector { .. } => format!("vector<{ty_name}>({args})"),
            TypeInner::Struct { .. } => format!("{ty_name}{{{args}}}"),
            _ => format!("{ty_name}{{{{{args}}}}}"),
        })
    }

    fn pointee(&self, s: &Scope<'a>, e: Expr) -> Result<TypeInner> {
        Ok(match self.resolved(s, e) {
            TypeInner::Pointer { base, .. } => self.module.types[*base].inner.clone(),
            TypeInner::ValuePointer { size: Some(n), scalar, .. } => TypeInner::Vector { size: *n, scalar: *scalar },
            TypeInner::ValuePointer { size: None, scalar, .. } => TypeInner::Scalar(*scalar),
            other => return unsupported(other),
        })
    }

    fn in_buffer(&self, s: &Scope<'a>, e: Expr) -> bool {
        self.resolved(s, e).pointer_space().and_then(buffer).is_some()
    }

    // A WGSL pointer is either a checked binding location or a reference to
    // a local value. No expression can convert between the two forms.
    fn pointer(&self, s: &Scope<'a>, e: Expr) -> Result<String> {
        let (base, index) = match s.function.expressions[e] {
            Expression::GlobalVariable(g) => {
                let name = format!("c.g{}", g.index());
                return Ok(if self.in_buffer(s, e) { format!("location({name})") } else { name });
            }
            Expression::LocalVariable(l) => return Ok(format!("l{}", l.index())),
            Expression::FunctionArgument(i) => return Ok(format!("a{i}")),
            Expression::AccessIndex { base, index } => {
                let t = self.pointee(s, base)?;
                if !self.in_buffer(s, e) {
                    return Ok(member(&t, &self.pointer(s, base)?, index));
                }
                if let TypeInner::Struct { members, .. } = t {
                    return Ok(format!("{}.member({}u)", self.pointer(s, base)?, members[index as usize].offset));
                }
                (base, format!("{index}u"))
            }
            Expression::Access { base, index } => (base, format!("u32({})", self.value(s, index)?)),
            ref other => return unsupported(other),
        };
        let p = self.pointer(s, base)?;
        if !self.in_buffer(s, e) {
            return Ok(format!("{p}.at({index})"));
        }
        let (count, stride) = match self.pointee(s, base)? {
            TypeInner::Vector { size, .. } => (size as u32, 4),
            TypeInner::Matrix { columns, rows, .. } => (columns as u32, if rows == VectorSize::Bi { 8 } else { 16 }),
            TypeInner::Array { size: ArraySize::Constant(n), stride, .. } => (n.get(), stride),
            TypeInner::Array { size: ArraySize::Dynamic, stride, .. } => {
                return Ok(format!("{p}.item({index}, {stride}u)"))
            }
            other => return unsupported(other),
        };
        Ok(format!("{p}.item({index}, {stride}u, {count}u)"))
    }

    fn value(&self, s: &Scope<'a>, e: Expr) -> Result<String> {
        match s.function.expressions[e] {
            Expression::Literal(_) | Expression::Constant(_) | Expression::ZeroValue(_) => {
                // The copy of a constant ends with its statement. Thus the
                // largest copy counts, and not the sum.
                within("A constant array must not", self.array_bytes(self.resolved(s, e)), FUNCTION_BYTES)?;
                self.constant(&s.function.expressions, e)
            }
            Expression::FunctionArgument(i) => Ok(format!("a{i}")),
            _ if self.resolved(s, e).pointer_space().is_some() => self.pointer(s, e),
            _ => {
                self.reads.borrow_mut().insert(e);
                Ok(format!("e{}", e.index()))
            }
        }
    }

    // The start of the statement that gives a value its name.
    fn define(&self, s: &Scope<'a>, e: Expr) -> Result<String> {
        self.reserve(self.array_bytes(self.resolved(s, e)))?;
        Ok(format!("{}e{} = ", if self.carried.contains(&e) { "" } else { "const auto " }, e.index()))
    }

    // The compiler keeps a scalar or a vector in registers. An array takes
    // memory of each invocation, as a variable of the function does.
    fn array_bytes(&self, inner: &TypeInner) -> u64 {
        match inner {
            TypeInner::Array { .. } => u64::from(inner.size(self.module.to_ctx())),
            TypeInner::Struct { members, .. } => {
                members.iter().map(|m| self.array_bytes(&self.module.types[m.ty].inner)).sum()
            }
            _ => 0,
        }
    }

    fn reserve(&self, bytes: u64) -> Result<()> {
        self.bytes.set(self.bytes.get() + bytes);
        within("The variables and array values of a function", self.bytes.get(), FUNCTION_BYTES)
    }

    fn size(&self, ty: Handle<Type>) -> u64 {
        u64::from(self.module.types[ty].inner.size(self.module.to_ctx()))
    }

    fn expression(&self, s: &Scope<'a>, e: Expr) -> Result<Option<String>> {
        use Expression as E;
        let value = |x| self.value(s, x);
        let list = |args: &[Expr]| args.iter().copied().map(value).collect::<Result<Vec<_>>>();
        let result = match &s.function.expressions[e] {
            E::Literal(_)
            | E::Constant(_)
            | E::ZeroValue(_)
            | E::FunctionArgument(_)
            | E::LocalVariable(_)
            | E::GlobalVariable(_)
            | E::CallResult(_)
            | E::AtomicResult { .. }
            | E::WorkGroupUniformLoadResult { .. } => return Ok(None),
            E::Compose { ty, components } => self.compose(*ty, list(components)?)?,
            E::Access { .. } | E::AccessIndex { .. } if self.resolved(s, e).pointer_space().is_some() => {
                return Ok(None)
            }
            E::Access { base, index } => format!("{}.at(u32({}))", value(*base)?, value(*index)?),
            E::AccessIndex { base, index } => member(self.resolved(s, *base), &value(*base)?, *index),
            E::Splat { size, value: x } => format!("splat<{}>({})", *size as u8, value(*x)?),
            E::Swizzle { size, vector, pattern } => {
                let v = value(*vector)?;
                let parts =
                    pattern[..*size as usize].iter().map(|p| format!("{v}.at({}u)", *p as u8)).collect::<Vec<_>>();
                format!("{}{{{{{}}}}}", self.value_type(s, e)?, parts.join(", "))
            }
            E::Load { pointer } => {
                let p = self.pointer(s, *pointer)?;
                let ty = self.value_type(s, e)?;
                match (self.in_buffer(s, *pointer), matches!(self.pointee(s, *pointer)?, TypeInner::Atomic(_))) {
                    (true, false) => format!("{p}.get<{ty}>()"),
                    (true, true) => format!("{p}.atomic<{ty}>(Op::Load)"),
                    (false, true) => format!("atomic_op({p}, Op::Load)"),
                    (false, false) => p,
                }
            }
            E::Unary { op, expr } => {
                let name = match op {
                    UnaryOperator::Negate => "neg",
                    UnaryOperator::LogicalNot => "lnot",
                    UnaryOperator::BitwiseNot => "bnot",
                };
                format!("{name}({})", value(*expr)?)
            }
            E::Binary { op, left, right } => {
                use BinaryOperator as B;
                let name = match op {
                    B::Add => "add",
                    B::Subtract => "sub",
                    B::Multiply => "mul",
                    B::Divide => "div",
                    B::Modulo => "mod",
                    B::Equal => "eq",
                    B::NotEqual => "ne",
                    B::Less => "lt",
                    B::LessEqual => "le",
                    B::Greater => "gt",
                    B::GreaterEqual => "ge",
                    B::And => "band",
                    B::ExclusiveOr => "bxor",
                    B::InclusiveOr => "bor",
                    // Naga writes `&&` and `||` as a branch, because the right side may not run.
                    B::LogicalAnd | B::LogicalOr => return unsupported(op),
                    B::ShiftLeft => "shl",
                    B::ShiftRight => "shr",
                };
                format!("{name}({}, {})", value(*left)?, value(*right)?)
            }
            E::Select { condition, accept, reject } => {
                format!("sel({}, {}, {})", value(*condition)?, value(*accept)?, value(*reject)?)
            }
            E::Relational { fun, argument } => {
                let name = match fun {
                    RelationalFunction::All => "all",
                    RelationalFunction::Any => "any",
                    // WGSL has no such function.
                    RelationalFunction::IsNan | RelationalFunction::IsInf => return unsupported(fun),
                };
                format!("m_{name}({})", value(*argument)?)
            }
            E::Math { fun, arg, arg1, arg2, arg3 } => {
                let args =
                    [Some(*arg), *arg1, *arg2, *arg3].into_iter().flatten().map(value).collect::<Result<Vec<_>>>()?;
                let name = math_name(*fun)?;
                let result = if matches!(fun, MathFunction::Modf | MathFunction::Frexp) {
                    format!("<{}>", self.value_type(s, e)?)
                } else {
                    String::new()
                };
                format!("m_{name}{result}({})", args.join(", "))
            }
            E::Bitcast { expr, .. } => format!("bits<{}>({})", self.value_type(s, e)?, value(*expr)?),
            E::As { expr, target } => {
                let x = value(*expr)?;
                if matches!(self.resolved(s, *expr), TypeInner::Matrix { .. }) {
                    x
                } else {
                    format!("to_{}({x})", scalar(*target)?)
                }
            }
            E::ArrayLength(p) => {
                let TypeInner::Array { stride, .. } = self.pointee(s, *p)? else { return unsupported("array length") };
                format!("{}.length({stride}u)", self.pointer(s, *p)?)
            }
            E::Override(_)
            | E::ImageSample { .. }
            | E::ImageLoad { .. }
            | E::ImageQuery { .. }
            | E::Derivative { .. }
            | E::RayQueryVertexPositions { .. }
            | E::RayQueryProceedResult
            | E::RayQueryGetIntersection { .. }
            | E::HitObjectQuery { .. }
            | E::SubgroupBallotResult
            | E::SubgroupOperationResult { .. }
            | E::CooperativeLoad { .. }
            | E::CooperativeMultiplyAdd { .. } => return unsupported(&s.function.expressions[e]),
        };
        Ok(Some(result))
    }

    fn block(&mut self, s: &Scope<'a>, block: &Block, depth: usize) -> Result<()> {
        let indent = "    ".repeat(depth);
        macro_rules! line {
            ($($arg:tt)*) => {{
                let text=format!($($arg)*);
                writeln!(self.out,"{indent}{text}").unwrap()
            }}
        }
        for (statement, span) in block.span_iter() {
            self.span = *span;
            match statement {
                Statement::Emit(range) => {
                    for e in range.clone() {
                        self.span = s.function.expressions.get_span(e);
                        if let Some(expr) = self.expression(s, e)? {
                            line!("{}{expr};", self.define(s, e)?);
                        }
                    }
                }
                Statement::Block(body) => {
                    line!("{{");
                    self.block(s, body, depth + 1)?;
                    line!("}}");
                }
                Statement::If { condition, accept, reject } => {
                    line!("if ({}) {{", self.value(s, *condition)?);
                    self.block(s, accept, depth + 1)?;
                    if !reject.is_empty() {
                        line!("}} else {{");
                        self.block(s, reject, depth + 1)?;
                    }
                    line!("}}");
                }
                Statement::Switch { selector, cases } => {
                    line!("switch ({}) {{", self.value(s, *selector)?);
                    for case in cases {
                        match case.value {
                            SwitchValue::I32(v) => line!("case i32({}u): {{", v as u32),
                            SwitchValue::U32(v) => line!("case {v}u: {{"),
                            SwitchValue::Default => line!("default: {{"),
                        }
                        self.block(s, &case.body, depth + 1)?;
                        line!("}}{}", if case.fall_through { "" } else { " break;" });
                    }
                    line!("}}");
                }
                // Run continuing at the top of each round after the first. This
                // gives a C++ continue the WGSL meaning inside a switch too.
                Statement::Loop { body, continuing, break_if } => {
                    let text = std::mem::take(&mut self.out);
                    let reads = self.reads.take();
                    self.block(s, continuing, depth + 2)?;
                    if let Some(e) = break_if {
                        line!("        if ({}) break;", self.value(s, *e)?);
                    }
                    let next = std::mem::replace(&mut self.out, text);
                    let next_reads = self.reads.replace(reads);

                    line!("{{ Rounds rounds;{}", if next.is_empty() { "" } else { " bool first = true;" });
                    // Continuing can read a value of the body. Declare it before
                    // the loop, because a C++ scope ends with its round.
                    let carried = named(body).into_iter().filter(|e| next_reads.contains(e)).collect::<Vec<_>>();
                    for &e in &carried {
                        line!("{} e{}{{}};", self.value_type(s, e)?, e.index());
                    }
                    self.reads.borrow_mut().extend(next_reads);
                    self.carried.extend(&carried);
                    line!("do {{");
                    if !next.is_empty() {
                        line!("    if (!first) {{\n{next}{indent}    }}");
                        line!("    first = false;");
                    }
                    self.block(s, body, depth + 1)?;
                    line!("}} while (rounds.next()); }}");
                    self.carried.retain(|e| !carried.contains(e));
                }
                Statement::Break => line!("break;"),
                Statement::Continue => line!("continue;"),
                Statement::Return { value: Some(v) } => line!("return {};", self.value(s, *v)?),
                Statement::Return { value: None } => line!("return;"),
                Statement::ControlBarrier(_) => line!("sync_group();"),
                Statement::Store { pointer, value } => {
                    let p = self.pointer(s, *pointer)?;
                    let v = self.value(s, *value)?;
                    match (self.in_buffer(s, *pointer), matches!(self.pointee(s, *pointer)?, TypeInner::Atomic(_))) {
                        (true, true) => line!("{p}.atomic(Op::Exchange, {v});"),
                        (true, false) => line!("{p}.put({v});"),
                        (false, true) => line!("atomic_op({p}, Op::Exchange, {v});"),
                        (false, false) => line!("{p} = {v};"),
                    }
                }
                Statement::Atomic { pointer, fun, value, result } => {
                    use AtomicFunction as A;
                    let p = self.pointer(s, *pointer)?;
                    let v = self.value(s, *value)?;
                    let binding = self.in_buffer(s, *pointer);
                    let prefix = result.map_or(Ok(String::new()), |r| self.define(s, r))?;
                    let op = match fun {
                        A::Add => "Add",
                        A::Subtract => "Sub",
                        A::And => "And",
                        A::ExclusiveOr => "Xor",
                        A::InclusiveOr => "Or",
                        A::Min => "Min",
                        A::Max => "Max",
                        A::Exchange { compare: None } => "Exchange",
                        A::Exchange { compare: Some(c) } => {
                            let compare = self.value(s, *c)?;
                            let ty = self.value_type(s, result.ok_or("Missing compare result.")?)?;
                            if binding {
                                line!("{prefix}{p}.compare<{ty}>({v}, {compare});")
                            } else {
                                line!("{prefix}compare_exchange<{ty}>({p}, {v}, {compare});")
                            }
                            continue;
                        }
                    };
                    if binding {
                        line!("{prefix}{p}.atomic(Op::{op}, {v});")
                    } else {
                        line!("{prefix}atomic_op({p}, Op::{op}, {v});")
                    }
                }
                Statement::WorkGroupUniformLoad { pointer, result } => {
                    line!("sync_group();");
                    line!("{}{};", self.define(s, *result)?, self.pointer(s, *pointer)?);
                    line!("sync_group();");
                }
                Statement::Call { function, arguments, result } => {
                    self.calls.insert(*function);
                    let mut args = vec!["c".to_string()];
                    for &e in arguments {
                        args.push(self.value(s, e)?)
                    }
                    let prefix = result.map_or(Ok(String::new()), |r| self.define(s, r))?;
                    line!("{prefix}f{}({});", function.index(), args.join(", "));
                }
                Statement::Kill
                | Statement::MemoryBarrier(_)
                | Statement::ImageStore { .. }
                | Statement::ImageAtomic { .. }
                | Statement::RayQuery { .. }
                | Statement::RayPipelineFunction(_)
                | Statement::HitObject { .. }
                | Statement::SubgroupBallot { .. }
                | Statement::SubgroupGather { .. }
                | Statement::SubgroupCollectiveOperation { .. }
                | Statement::SubgroupBallotFindBit { .. }
                | Statement::CooperativeStore { .. }
                | Statement::DebugPrintf { .. } => return unsupported(statement),
            }
        }
        Ok(())
    }

    fn input(&self, ty: Handle<Type>, binding: &Option<Binding>) -> Result<String> {
        use BuiltIn as B;
        match (binding, &self.module.types[ty].inner) {
            (Some(Binding::BuiltIn(b)), _) => Ok(match b {
                B::GlobalInvocationId => "c.global",
                B::LocalInvocationId => "c.local",
                B::LocalInvocationIndex => "c.index",
                B::WorkGroupId => "c.group",
                B::NumWorkGroups => "c.groups",
                B::WorkGroupSize => "c.size",
                other => return unsupported(other),
            }
            .into()),
            (None, TypeInner::Struct { members, .. }) => {
                let args = members.iter().map(|m| self.input(m.ty, &m.binding)).collect::<Result<Vec<_>>>()?;
                Ok(format!("{}{{{}}}", self.ty(ty)?, args.join(", ")))
            }
            _ => unsupported(binding),
        }
    }

    fn function(&mut self, s: Scope<'a>, name: &str, entry: bool) -> Result<()> {
        let f = s.function;
        let mut args = vec!["Ref<Context> c".to_string()];
        let mut inputs = String::new();
        for (n, arg) in f.arguments.iter().enumerate() {
            if entry {
                writeln!(inputs, "    const auto a{n} = {};", self.input(arg.ty, &arg.binding)?).unwrap();
            } else {
                args.push(format!("{} a{n}", self.ty(arg.ty)?));
            }
        }
        let ret = match &f.result {
            Some(r) => self.ty(r.ty)?,
            None => "void".into(),
        };
        writeln!(self.out, "FN {ret} {name}({}) {{\n{inputs}", args.join(", ")).unwrap();
        self.bytes.set(0);
        for (h, var) in f.local_variables.iter() {
            self.span = f.local_variables.get_span(h);
            self.reserve(self.size(var.ty))?;
            let init = match var.init {
                Some(e) => self.constant(&f.expressions, e)?,
                None => "{}".into(),
            };
            writeln!(self.out, "    {} l{} = {init};", self.ty(var.ty)?, h.index()).unwrap();
        }
        self.block(&s, &f.body, 1)?;
        self.out.push_str("}\n");
        Ok(())
    }

    fn kernel(&mut self, module: &'a super::Module, index: usize) -> Result<()> {
        let entry = &self.module.entry_points[index];
        let info = module.info.get_entry_point(index);
        self.out.push_str(include_str!("cuda_prelude.h"));
        self.structs(&module.info)?;
        let mut fields = String::new();
        let mut init = String::new();
        let mut shared = String::new();
        let mut clear = String::new();
        let (mut private, mut workgroup) = (0, 0);
        let mut params = std::collections::BTreeMap::new();
        for (h, g) in self.module.global_variables.iter() {
            if info[h].is_empty() {
                continue;
            }
            self.span = self.module.global_variables.get_span(h);
            let n = h.index();
            if let Some(ty) = buffer(g.space) {
                let b = g.binding.ok_or("A buffer needs a binding.")?;
                params.insert((b.group, b.binding), format!("{ty} b{n}"));
                writeln!(fields, "    {ty} g{n};").unwrap();
                write!(init, ", b{n}").unwrap();
                continue;
            }
            match g.space {
                AddressSpace::WorkGroup => {
                    workgroup += self.size(g.ty);
                    within("The workgroup variables", workgroup, WORKGROUP_BYTES)?;
                    let ty = self.ty(g.ty)?;
                    writeln!(fields, "    Ref<{ty}> g{n};").unwrap();
                    writeln!(shared, "    SHARED {ty} g{n};").unwrap();
                    writeln!(clear, "        g{n} = {{}};").unwrap();
                    write!(init, ", g{n}").unwrap();
                }
                AddressSpace::Private => {
                    private += self.size(g.ty);
                    within("The private variables", private, PRIVATE_BYTES)?;
                    writeln!(fields, "    {} g{n};", self.ty(g.ty)?).unwrap();
                    let v = match g.init {
                        Some(e) => self.constant(&self.module.global_expressions, e)?,
                        None => "{}".into(),
                    };
                    write!(init, ", {v}").unwrap();
                }
                AddressSpace::Handle => return Err("A texture or a sampler has no CUDA form.".into()),
                _ => return unsupported(g.space),
            }
        }
        self.out.push_str("struct Context {\n    V<u32, 3> global, local, group, groups, size;\n    u32 index;\n");
        writeln!(self.out, "{fields}}};").unwrap();

        // Naga orders callees before callers. Walk backward to find each
        // reachable function, then emit their definitions in forward order.
        let mut output = std::mem::take(&mut self.out);
        self.function(Scope { function: &entry.function, info }, "entry", true)?;
        let mut functions = vec![std::mem::take(&mut self.out)];
        for (h, f) in self.module.functions.iter().rev() {
            if self.calls.contains(&h) {
                self.span = self.module.functions.get_span(h);
                self.function(Scope { function: f, info: &module.info[h] }, &format!("f{}", h.index()), false)?;
                functions.push(std::mem::take(&mut self.out));
            }
        }
        for function in functions.into_iter().rev() {
            output.push_str(&function)
        }
        let params = params.into_values().collect::<Vec<_>>().join(", ");
        let [x, y, z] = entry.workgroup_size;
        writeln!(output, "KERNEL caliper_main({params}) {{").unwrap();
        writeln!(output, "    const V<u32, 3> size{{{{{x}u, {y}u, {z}u}}}};").unwrap();
        output.push_str("    const u32 index = local_index();\n    const auto local = local_id(index, size);\n    const auto group = block_id();\n");
        if !shared.is_empty() {
            writeln!(output, "{shared}    if (index == 0u) {{\n{clear}    }}\n    sync_group();").unwrap();
        }
        writeln!(
            output,
            "    Context c{{add(mul(group, size), local), local, group, grid_size(), size, index{init}}};"
        )
        .unwrap();
        output.push_str("    entry(c);\n}\n}\n");
        self.out = output;
        Ok(())
    }
}

// WGSL has no outer product or inverse builtin. Match all Naga variants
// explicitly so an upgrade cannot silently select a missing overload.
fn math_name(fun: MathFunction) -> Result<&'static str> {
    use MathFunction::*;
    Ok(match fun {
        Abs => "abs",
        Min => "min",
        Max => "max",
        Clamp => "clamp",
        Saturate => "saturate",
        Cos => "cos",
        Cosh => "cosh",
        Sin => "sin",
        Sinh => "sinh",
        Tan => "tan",
        Tanh => "tanh",
        Acos => "acos",
        Asin => "asin",
        Atan => "atan",
        Atan2 => "atan2",
        Asinh => "asinh",
        Acosh => "acosh",
        Atanh => "atanh",
        Radians => "radians",
        Degrees => "degrees",
        Ceil => "ceil",
        Floor => "floor",
        Round => "round",
        Fract => "fract",
        Trunc => "trunc",
        Modf => "modf",
        Frexp => "frexp",
        Ldexp => "ldexp",
        Exp => "exp",
        Exp2 => "exp2",
        Log => "log",
        Log2 => "log2",
        Pow => "pow",
        Dot => "dot",
        Dot4I8Packed => "dot4i8packed",
        Dot4U8Packed => "dot4u8packed",
        Cross => "cross",
        Distance => "distance",
        Length => "length",
        Normalize => "normalize",
        FaceForward => "faceforward",
        Reflect => "reflect",
        Refract => "refract",
        Sign => "sign",
        Fma => "fma",
        Mix => "mix",
        Step => "step",
        SmoothStep => "smoothstep",
        Sqrt => "sqrt",
        InverseSqrt => "inversesqrt",
        Transpose => "transpose",
        Determinant => "determinant",
        CountTrailingZeros => "ctz",
        CountLeadingZeros => "clz",
        CountOneBits => "popcount",
        ReverseBits => "reverse",
        ExtractBits => "extract",
        InsertBits => "insert",
        FirstTrailingBit => "ftb",
        FirstLeadingBit => "flb",
        Pack4x8snorm => "pack4x8snorm",
        Pack4x8unorm => "pack4x8unorm",
        Pack2x16snorm => "pack2x16snorm",
        Pack2x16unorm => "pack2x16unorm",
        Pack4xI8 => "pack4xi8",
        Pack4xU8 => "pack4xu8",
        Pack4xI8Clamp => "pack4xi8clamp",
        Pack4xU8Clamp => "pack4xu8clamp",
        Unpack4x8snorm => "unpack4x8snorm",
        Unpack4x8unorm => "unpack4x8unorm",
        Unpack2x16snorm => "unpack2x16snorm",
        Unpack2x16unorm => "unpack2x16unorm",
        Unpack4xI8 => "unpack4xi8",
        Unpack4xU8 => "unpack4xu8",
        // The validator of the library refuses the three functions that need a half float.
        Outer | Inverse | QuantizeToF16 | Pack2x16float | Unpack2x16float => return unsupported(fun),
    })
}

#[cfg(test)]
mod tests {
    use crate::*;

    fn refusal(source: &str, status: i32, line: u32) {
        let m = create(source.as_bytes(), DEFAULT_OPTIONS, None).unwrap_or_else(|e| panic!("{}", e.report));
        let mut text = Buffer { data: ptr::null_mut(), size: 0 };
        let mut error = Error { status: 0, line: 0, column: 0, message: ptr::null_mut(), report: ptr::null_mut() };
        // SAFETY: the module, name and output values live through both calls.
        unsafe {
            assert_eq!(caliper_wgsl_translate_cuda(&m, c"run".as_ptr(), &mut text, &mut error), status);
            assert!(text.data.is_null() && text.size == 0);
            assert!(!error.message.is_null());
            assert_eq!(error.line, line);
            caliper_wgsl_error_free(&mut error);
        }
    }

    #[test]
    fn cuda_requires_a_compute_entry() {
        refusal("@fragment fn run() {}", STATUS_ARGUMENT, 0);
    }

    #[test]
    fn cuda_reports_the_texture_declaration() {
        refusal(
            "\n@group(0) @binding(0) var t: texture_2d<f32>;\n@compute @workgroup_size(1) fn run() { let n = textureDimensions(t); }",
            STATUS_TRANSLATION,
            2,
        );
    }

    #[test]
    fn cuda_limits_the_sum_of_function_variables() {
        // 2048 words fill the WGSL function limit. The next word exceeds it.
        refusal(
            "@compute @workgroup_size(1) fn run() {\nvar a:array<u32,2048>;\nvar b:u32;\na[0]=b; }",
            STATUS_TRANSLATION,
            3,
        );
    }

    #[test]
    fn cuda_limits_the_sum_of_workgroup_variables() {
        // 4096 words fill the WebGPU workgroup limit.
        refusal(
            "var<workgroup> a:array<u32,4096>;\nvar<workgroup> b:u32;\n@compute @workgroup_size(1) fn run() { a[0]=b; }",
            STATUS_TRANSLATION,
            2,
        );
    }

    #[test]
    fn cuda_limits_the_sum_of_private_variables() {
        refusal(
            "var<private> a:array<u32,2048>;\nvar<private> b:u32;\n@compute @workgroup_size(1) fn run() { a[0]=b; }",
            STATUS_TRANSLATION,
            2,
        );
    }

    #[test]
    fn cuda_counts_an_array_value_with_the_variables() {
        // The value of a storage array is a copy in the memory of each invocation.
        refusal(
            "@group(0) @binding(0) var<storage, read_write> s:array<u32,2048>;\n@compute @workgroup_size(1) fn run() {\nvar b:u32;\nlet a=s;\ns[b]=a[1]; }",
            STATUS_TRANSLATION,
            4,
        );
    }

    #[test]
    fn cuda_limits_a_constant_array() {
        refusal(
            "@group(0) @binding(0) var<storage, read_write> s:array<u32>;\n@compute @workgroup_size(1) fn run(@builtin(local_invocation_index) i:u32) {\ns[0]=array<u32,2049>()[i]; }",
            STATUS_TRANSLATION,
            3,
        );
    }
}
