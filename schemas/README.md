# Operation schemas

- `gslib/` — the 48 WinGslib program schemas (imported) plus `_fragments/`, and new GSLIB schemas. WS3 adds `backend`/`bindings` to each.
- `native/` — native operation schemas (`"backend": "native"`, `fields` + `bindings`, no `sequence`).
- `bindings.schema.json` — JSON Schema (draft 2020-12) for the `bindings` block. Every schema's `bindings` must validate against it (CI check, WS3).

Grammar: `docs/schema-grammar.md`. Role vocabulary in code: `libs/gw_gslib/include/gw/gslib/roles.hpp`. Both are contract C5: changes need lead and user approval (`docs/plan.md` §8.4).
