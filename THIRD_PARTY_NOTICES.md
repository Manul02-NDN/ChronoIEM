# Third-Party Notices

`ChronoIEM` (`libchrono_iem`) is 100% sovereign clean-room C++20 / C99 code licensed under the **MIT License**.

## External Libraries Used
**None (`0` third-party libraries).**

All cryptography (`SHA-256`, `HMAC-SHA256-64`), audio codecs (`PCM16 TPDF`, `PCM24 Packed`, `ULAC-IEM-ADPCM`), forward error correction (`1+1 Micro-Offset Duplicate`, `3+1 Causal XOR-FEC`), DSP (`ZDF SVF EQ`, `Compressor`, `4x4 Hadamard Ambience`, `2nd-Order ADAA Limiter`), `PI-PLL + 32-tap Polyphase Kaiser-Sinc ASRC`, `Micro-PLC`, and `HardwareLatencyProbe` chirp correlator are implemented from scratch in this repository.

## Operating System APIs Linked
- **Windows:** Standard OS libraries only (`kernel32.dll`, `ws2_32.dll`, `qwave.dll`, MSVC Runtime).
- **Linux / Android / macOS / iOS:** Standard POSIX sockets (`sys/socket.h`, `netinet/in.h`), `pthread`, and C/C++ standard library.
