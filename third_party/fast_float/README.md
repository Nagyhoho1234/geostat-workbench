# fast_float

Header-only floating-point parser by Daniel Lemire and contributors,
<https://github.com/fastfloat/fast_float>, release v9.0.2 (commit
59cafef0c72a1d341484d89675eb97ef39efb370). `include/fast_float/fast_float.h` is
the release's single-header amalgamation, unmodified; the three licence files
come from the same tag. Licence: MIT OR Apache-2.0 OR BSL-1.0.

`gs::core::from_chars` (libs/imported/gs_core/include/gs/core/charconv.hpp) and
`gw::text::from_chars` (libs/gw_model/include/gw/model/number_text.hpp) use it
for every floating-point parse instead of `std::from_chars`, which Apple's libc++
provides only from macOS 26 (decision D53). It is vendored rather than taken from
a package manager because the macOS and Linux builds use Homebrew and apt, not
vcpkg, and Ubuntu 24.04 only packages the old 3.9 release.
The files are recorded in PROVENANCE.json; `tools/check_provenance.py` checks
their hashes.
