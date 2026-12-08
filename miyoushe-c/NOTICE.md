# Attribution

- KuroBBS game-sign protocol port: https://github.com/mxyooR/Kuro-autosignin (GPL-3.0). Full upstream license: LICENSE-KURO.
- KuroBBS SMS login port: https://github.com/mxyooR/Kuro_login (MIT), Copyright (c) 2025 MX. License: LICENSE-KURO-LOGIN.
- The combined executable with the Kuro module is distributed under GPL-3.0-or-later; the original Miyoushe module retains its MIT notice in LICENSE-MIYOUSHE. Sources and pinned dependency build scripts accompany this workspace distribution.

- Game check-in protocol reference: https://github.com/Womsxd/MihoyoBBSTools (MIT; original notice preserved in LICENSE).
- SMS and account session protocol cross-check: https://github.com/idk500/zzzod-plugin-mys-checkin and https://uigf.org/zh/mihoyo-api-collection/hoyolab/login/sms.html. This is an independent C implementation of the request/response protocol; Python implementation files are not bundled.
- Mbed TLS 3.6.7: https://github.com/Mbed-TLS/mbedtls (Apache-2.0 license option).
- Mbed TLS third-party Everest components: Copyright 2016-2018 INRIA and Microsoft Corporation, Apache-2.0.
- Mbed TLS third-party p256-m components retain their upstream copyright and license notices in vendor/mbedtls/3rdparty/p256-m/.
- cJSON 1.7.19: Copyright (c) 2009-2017 Dave Gamble and cJSON contributors, MIT.

No third-party library source was modified. Optimizations are compiler size optimization and removal of unused sections.
Third-party license texts are included alongside distribution binaries under licenses/.
