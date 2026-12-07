# Build verification

- ARM64 binary: 534,032 bytes (521.52 KiB).
- Existing Go binary: 6,357,152 bytes.
- Reduction: 91.60%.
- SHA-256: `ae38d8cca69f4d0799628c014bfe49b2435c23c50d0cfcb11a06292945dd1199`
- ELF64 little endian AArch64; no PT_INTERP or PT_DYNAMIC.
- Same-source Windows C build passed all offline self-tests.
- Application sources compiled with -Wall -Wextra -Wformat=2 -Wshadow (only the variadic formatting wrapper's nonliteral warning is disabled); no warnings.
- Read-only live HTTPS/API check with deliberately invalid test credentials reached the official API and returned retcode=-100, confirming certificate verification, HTTP and JSON transport. No SMS or real-account sign-in was performed.
- Router runtime/RSS and real-account SMS/check-in remain untested.
