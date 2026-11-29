# QSO-Zero packages

Built from 73a968db9d4db3e61e6bb04f6f8d7a7f134b444f on 2026-11-29 02:47 UTC.

| file | sha256 |
|---|---|
| qso-zero_0.2.10_arm64.deb | 44d50d9e23363b3b… |
| qso-zero_0.2.10_armhf.deb | b314058af7ef7a8d… |

On the Cardputer Zero: `dpkg --print-architecture` tells you which one you need (arm64 or armhf), then
`sudo apt install ./qso-zero_<version>_<arch>.deb`

DSP test results on each ARM architecture: `test-results-arm64.txt`, `test-results-armhf.txt`.
