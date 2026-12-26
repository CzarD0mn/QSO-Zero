# QSO-Zero packages

Built from 339d016731a9ec0fb61c4e607587019ca5f66203 on 2026-12-26 20:21 UTC.

| file | sha256 |
|---|---|
| qso-zero-uconsole_0.3.0~git20261226.339d016_arm64.deb | 0e76fb41375e92d2… |
| qso-zero_0.3.0~git20261226.339d016_arm64.deb | 9b1e8de6b754ade7… |
| qso-zero_0.3.0~git20261226.339d016_armhf.deb | ab8b563f69d77d62… |

Cardputer Zero: `qso-zero_<version>_<arch>.deb`. `dpkg --print-architecture` tells you which one you need (arm64 or armhf), then
`sudo apt install ./qso-zero_<version>_<arch>.deb`

ClockworkPi uConsole: `sudo apt install ./qso-zero-uconsole_<version>_arm64.deb`

Test results on each ARM architecture: `test-results-arm64.txt`, `test-results-armhf.txt`, `test-results-uconsole-arm64.txt`.
