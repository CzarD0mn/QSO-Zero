# QSO-Zero packages

Built from 74ad75227b5ba4ecd517c1fd0c916a7b164a339e on 2026-12-06 04:11 UTC.

| file | sha256 |
|---|---|
| qso-zero-uconsole_0.2.11~git20261206.74ad752_arm64.deb | f82490c6e4551c28… |
| qso-zero_0.2.11~git20261206.74ad752_arm64.deb | 29389476e6685d22… |
| qso-zero_0.2.11~git20261206.74ad752_armhf.deb | e5e5ea444666eb58… |

Cardputer Zero: `qso-zero_<version>_<arch>.deb`. `dpkg --print-architecture` tells you which one you need (arm64 or armhf), then
`sudo apt install ./qso-zero_<version>_<arch>.deb`

ClockworkPi uConsole: `sudo apt install ./qso-zero-uconsole_<version>_arm64.deb`

Test results on each ARM architecture: `test-results-arm64.txt`, `test-results-armhf.txt`, `test-results-uconsole-arm64.txt`.
