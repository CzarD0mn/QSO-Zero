# QSO-Zero packages

Built from 22adb80ac55644041ce478d5e921fe719049c0a5 on 2026-12-25 01:54 UTC.

| file | sha256 |
|---|---|
| qso-zero-uconsole_0.3.0_arm64.deb | 2e51cb4f1ba2c069… |
| qso-zero_0.3.0_arm64.deb | c941bb3a0a824888… |
| qso-zero_0.3.0_armhf.deb | a6e8a5b746dce870… |

Cardputer Zero: `qso-zero_<version>_<arch>.deb`. `dpkg --print-architecture` tells you which one you need (arm64 or armhf), then
`sudo apt install ./qso-zero_<version>_<arch>.deb`

ClockworkPi uConsole: `sudo apt install ./qso-zero-uconsole_<version>_arm64.deb`

Test results on each ARM architecture: `test-results-arm64.txt`, `test-results-armhf.txt`, `test-results-uconsole-arm64.txt`.
