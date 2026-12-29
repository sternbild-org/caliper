# Bound Text

A bound text formats live values and state into a short text. Its language has named fields, number formats and literal units, and no expressions.

## Format Language

<!-- fragment: Supply the field names and literal text from the panel format. -->
```text
text   = { literal | "{{" | "}}" | field }
field  = "{" name [ ":" format ] "}"
name   = a key of the fields table or the implicit value of a bound value slot
format = [ "," ] "d" | [ "," ] [ "." digits ] ( "f" | "e" | "g" | "%" ) | "s" | "si" [ "." digits ]
digits = one to three decimal digits with a value from 0 to 20, or 1 to 20 for "si"
```

<!-- fragment: Supply the blueprint, a layout entry, cursor and state values, and a pick from the world panel's terrain entity. -->
```toml
[[panel]]
id = "now"
primitive = "text"
title = "Now"
options = { format = "Step {step:,d}  Token {token:d}  Value {value:.3f}", fields = { step = { state = "cursor", field = "step" }, token = { state = "token" }, value = { selection = "world", entity = "terrain", field = "value" } } }
```

<!-- by hand: The parser and formatter in src/core/text/bound_text.cpp interpret the formats and compute the output for the sample value. -->
| Format | Output for 12345.678 |
|---|---|
| `d`, `,d` | `12346`, `12,346` |
| `.2f` | `12345.68` |
| `.2e` | `1.23e+04` |
| `.3g` | `1.23e+04` |
| `.1%` | `1234567.8%` |
| `si.3` | `12.3k` |
| `s` | The value as text |

The doubled braces `{{` and `}}` write a literal brace. A field binds a source, a column in the form `<source>.<column>`, or a [reference](state-and-references.md#reference-forms). A source gives a tensor of one element or the last point of a series at the cursor. A larger tensor shows its shape, such as `[16]`. A field without a value shows a dash. A format that does not fit the type of its value shows `?`.

A field such as `metrics.score` reads the number in the `score` column of the last visible row of `metrics`.
If the table has a `step` column, a held cursor excludes rows with a later step.
An unknown column gives the same `resolve.unknown_column` error as a panel slot.

An unknown field name, an open brace and a nested brace are `blueprint.bad_format`. So is a format that does not fit a type that the validator knows. A format has at most 1,024 characters and at most 16 fields. The output has at most 1,024 characters, and a longer output ends with an ellipsis. The draw path formats bound text again when a value changes.

## Text Places

A bound text stands in two places:

- **Text panel.** The options `format` and `fields`. They exclude the static option `text`, and both together are `blueprint.bad_value`. A bound `value` slot is optional and supplies the field `value` when its source holds one element.
- **Annotation.** The keys `text` and `fields` of each [annotation](annotations.md) kind.

`panel.data` of a text panel gives `value` from the bound slot and `fields` for bound text, and not the formatted text. The formatted text shows in `capture.frame` and in `panel.render`. Custom status rows inside `primitive = "ui"` panels use `ui.text_mono` ([UI Pieces](../development/piece-interfaces.md#layout-and-widgets)).
