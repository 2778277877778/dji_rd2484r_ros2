# Third-party notices

## RD2484R real-capture test fixture

- Files: `test/data/qiaoen_real_0x00f0_frames.bin`,
  `test/data/qiaoen_real_0x00f0_expected.txt`
- Origin: `qiaoen_python/RD2484R`, commit
  `97deb071503e619d7f9c81a08d4ce0da5e77aef9`, paths
  `bridge/android/app/src/test/resources/frames.bin` and `expected.txt`.
- Description: 60 UDP payloads of message `0x00F0`, extracted by the upstream
  author from a private real-hardware pcap using `make_testdata.py`, plus the
  upstream decoder's expected values. The fixture is redistributed here
  unmodified for interoperability and regression testing.
- Upstream license: MIT (Copyright (c) qiaoen_python/RD2484R contributors).
  See `test/data/LICENSE.qiaoen_RD2484R`.
- SHA-256 of the upstream-derived files (before adding this notice):
  - frames: `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a`
  - expected: `fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85`

No DJI firmware, firmware keys, vendor binaries, or Wi-Fi firmware blobs are
included in this repository.
