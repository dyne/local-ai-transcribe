# Frame decoding fixtures

These small synthetic inputs supplement the frozen v2.2.0 L1 corpus. The source
waveform contains endpoints, unsigned midpoint, clipping values and unequal
stereo channels. `first-stream.mkv` has two tracks: 0.25 in the first and 0.75
in the default-disposition second track. `no-audio.mkv` contains video alone.
`delayed-aac.m4a` includes encoder priming and a partial input tail, requiring
complete packet and decoder draining rather than a fixed output/input ratio.
`delayed-wma.asf` additionally emits one of its two reference frames only when
the decoder receives the EOF flush packet. Omitting decoder drain loses that
frame and fails the native sample/length comparison.

`packed-float{32,64}-7.1.wav` repeats large opposite-sign channel values mixed
with unit values. NumPy 2.2.6 reduces the contiguous channels with its pairwise
summation order and produces 0.5; sequential float summation would produce
0.25. Native unit cases separately retain the sequential planar result and the
contiguous reduction of a one-sample planar frame, plus block/recursive channel
counts and int64-to-double accumulation. The small pairwise reduction adapter
retains NumPy's BSD notice in `native/third-party/NUMPY-LICENSE.txt`.

The `.f32` files are mono little-endian float32 from unchanged v2.2.0
`decode_audio_frame`. `frames.json` records media/waveform hashes, frame lengths,
formats, sample rates and PyAV/FFmpeg versions. Native tests compare every
frame length and every sample with the L1 acceptance bounds (max 1e-6, RMS
1e-7). All other media here is generated synthetic data, with no external
recording or model. The AAC fixture retains its small codec tail in the oracle.

To regenerate in the separate Python reference environment, from the repository
root, run `.venv/bin/python tools/reference/capture_decode.py tests/fixtures/decode`.
This uses system FFmpeg 7.1.5 and PyAV 18.1.1 with FFmpeg 8 libraries on the
observed Linux host. Native configure, build and CTest read committed fixtures
and use no Python. Fixture regeneration can change container metadata bytes;
check both waveform results and the updated media hashes.

`clock/` contains decoded-frame descriptions and exact expected windows from
the unchanged v2 `iter_media_chunks`, with hashes in `clock/index.json`.
Cases cover origin offsets, forward/backward gaps, absent timestamps, rate
changes, exact/above discontinuity thresholds, partial tails, empty frames and
fractional window lengths. Native tests feed the same frames into `MediaReader`
and compare every sample and metadata field. Regenerate these text fixtures
with `.venv/bin/python tools/reference/capture_clock.py tests/fixtures/decode/clock`.
The native suite separately reads the real L1 media files, checks duration
fallback/unknown totals and invalid values, and measures long-file storage.
