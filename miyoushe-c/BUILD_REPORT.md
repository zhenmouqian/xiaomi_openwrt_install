# Build verification — Miyoushe + KuroBBS

- ARM64 static executable: 548,104 bytes (535.26 KiB).
- SHA-256: `217ea7cd7738d4942bf01fb39f41812922cb653e51ee64882a25639f479b6867`
- ELF64 AArch64, no interpreter or dynamic-library dependency.
- Same-source Windows C build: Miyoushe and KuroBBS offline tests passed.
- New/changed C sources checked with -Wall -Wextra -Wformat=2 -Wshadow; no warnings (variadic wrapper exception retained from earlier build).
- Kuro fixtures cover Wuthering Waves/PGR, multi-role processing, form encoding, SMS login response parsing, token expiry, account mismatch, empty/malformed role lists, duplicate sign code 1511, server override, query-only mode and preserving old credentials on login failure.
- CLI tests cover default platform separation, invalid phone preserving the config, game listing and rejecting unsupported refresh mode.
- Live read-only Kuro mineV2 request with deliberately invalid test credentials completed HTTPS and returned code 220. No real SMS or game sign-in was performed.
- Existing Miyoushe commands remain the default; Kuro requires --platform kuro and defaults to kuro.json.
- Kuro --status checks login/role binding only; it does not determine whether today was signed.
- Router runtime, real phone login and real game rewards remain untested.
