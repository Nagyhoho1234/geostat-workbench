#pragma once
// =============================================================================
//  gs_mathtext/serializer.hpp — Appendix B Math-Text serializer (Task T-012).
//
//  serialize_mathtext() turns a MathTextDoc back into markup text.  For tokens
//  parsed from source, the exact original spelling ("raw") is emitted, making
//  parse/serialize a lossless round trip.  Programmatically constructed tokens
//  (empty `raw`) are emitted in canonical form: lowercase instruction names,
//  single terminating space, `\f"Face" `, `\color (r,g,b,a) `, `\dt("fmt") `.
//  Literal '\', '{' and '}' inside Text tokens are escaped as "\\", "\{" and
//  "\}".
// =============================================================================

#include "parser.hpp"

#include <string>

namespace gs::mathtext {

// Emits the exact spelling previously parsed (`raw`), falling back to canonical
// spelling for tokens built programmatically.
[[nodiscard]] std::string serialize_mathtext(const MathTextDoc& doc);

// Always emits canonical spelling, ignoring any preserved `raw` source text.
[[nodiscard]] std::string serialize_mathtext_canonical(const MathTextDoc& doc);

// Canonical spelling for a single token (ignores `raw`).
[[nodiscard]] std::string serialize_token_canonical(const MathTextToken& token);

}  // namespace gs::mathtext
