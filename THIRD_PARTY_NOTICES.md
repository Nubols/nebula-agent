# Third-party notices

Nebula's own code is MIT licensed. The files below retain their upstream
licenses and copyright notices; the root LICENSE does not replace them.
Include this file and the licenses directory with source and binary releases.

| Component | Included files | Version / origin | License |
| --- | --- | --- | --- |
| JSON for Modern C++ | `include/json.hpp` | nlohmann/json 3.12.0 | MIT; embedded Abseil portions Apache-2.0 |
| cpp-httplib | `include/httplib.h` | yhirose/cpp-httplib 0.43.1 | MIT |
| linenoise (modified fork) | `src/linenoise.c`, `include/linenoise.h` | antirez/linenoise; upstream notices retained, original revision not recorded | BSD-2-Clause |
| nanobench formatting configuration (adapted) | `.clang-format` | martinus/nanobench LLVM-based configuration | MIT |

License texts are in [licenses](licenses/). JSON also contains MIT-licensed
code credited to Björn Hoehrmann, Florian Loitsch and Evan Nemerson; their
attributions remain in the header and `licenses/json-third-party-MIT.txt`.
The embedded Abseil utility code is credited to the Abseil Authors (2018),
from revision `10cb35e459f5ecca5b2ff107635da0bfa41011b4`; see
`licenses/Abseil-Apache-2.0.txt`. The vendored cpp-httplib header carries
Copyright (c) 2026 Yuji Hirose, in addition to the upstream license text.

Upstream sources:
- https://github.com/nlohmann/json/tree/v3.12.0
- https://github.com/yhirose/cpp-httplib/tree/v0.43.1
- https://github.com/antirez/linenoise
- https://github.com/abseil/abseil-cpp/tree/10cb35e459f5ecca5b2ff107635da0bfa41011b4
- https://github.com/martinus/nanobench

libcurl and OpenSSL are linked system dependencies, not vendored here.
Release packages that redistribute dependency libraries must include the
licenses and notices for those exact library builds. Compiler runtimes and
optional profiling dependencies likewise need checking for each binary package.
