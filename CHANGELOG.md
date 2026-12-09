# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and the project follows [Semantic Versioning](https://semver.org/).

## Unreleased

Changes on `main` after `v0.1.0-beta.1`, taken from the git history.

### Added

- Studio window as the default GUI (`ave_gui`): media list, before/after compare viewer, timeline, and export queue. The original pipeline editor remains available as `ave_gui --classic`.
- GPU encoder options (VAAPI and AMF) with constant-QP rate control, plus `AVE_VAAPI_DEVICE` to pick the render node.
- Source preparation passes through FFmpeg: trim, deinterlace, and stabilize.
- Dial models: catalog entries whose strength is a model input, with `tools/dial_models/export_dial_models.py` to export them.
- Depth Anything 3 Small for 2D-to-3D on MiGraphX, with `tools/da3_export/` to export the ONNX file.
- Scale-aware automatic model choice and backend reuse.
- Tests for encoder arguments, source preparation, ONNX input probing, fusable activations, and the RGB8 tail.

### Changed

- Faster MiGraphX inference: PReLU activations folded into convolutions, 8-bit conversion on the GPU, app-owned device buffers, frame overlap, and decode-ahead. Each can be disabled with an `AVE_MIGRAPHX_*` or `AVE_DECODE_AHEAD` switch listed in the README.
- Faster 2D-to-3D depth post-processing.

### Fixed

- Several rounds of review fixes covering the engine, Studio, FFmpeg passes, compile exit codes, and portability.

## [0.1.0-beta.1] - 2026-04-13

### Added

- Installed release documentation for licensing, security, release operations, and packaging.
- Native package checksum sidecars and release checksum manifest generation.
- A benchmark snapshot workflow and documentation surfacing for current MiGraphX results.

### Changed

- Package metadata now declares the MIT license consistently across Arch and RPM packaging templates.
- Release workflow documentation now reflects checksum publication and packaged release documentation.
- User-facing repository documentation has been rewritten to separate support expectations, packaging details, and benchmark evidence more clearly.

### Security

- Enforced HTTPS-only model downloads with explicit TLS verification, redirect limits, and network timeouts.
- Hardened temporary files and directories used by FFmpeg stderr capture, archive extraction, ONNX rewrite helpers, and PyTorch export helpers.
- Rejected unsafe shell-bound FFmpeg codec, preset, and profile tokens before spawning FFmpeg.
- Validated model download filenames so downloaded artifacts cannot escape the model cache directory.
- Cleaned up partial download artifacts when multi-file or archive-backed model downloads fail.
- Fixed model download bookkeeping to use the live model record, including custom manifest entries, instead of assuming every downloadable model is part of the built-in catalog.
