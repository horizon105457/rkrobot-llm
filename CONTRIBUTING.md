# Contributing to RKRobot LLM

Run these checks from the repository root with a C++17 compiler, make,
Python 3 and OpenSSL development headers. They use a temporary Unix socket
and simulated conversion inputs.

```sh
make check
python3 -B -m unittest discover -s host
```

Include a small regression case for changes to the HTTP contract, request
validation, configuration or model conversion. For engine and packaging
changes, report the [ARM64 build](README.md#build-the-arm64-package), RKLLM
version and any board tests separately. The target service stays disabled
until an operator selects a model.

Use synthetic prompts and manifests. Keep local checkpoints, calibration
data, vendor SDKs, device logs and credentials out of patches. Preserve
source attribution and include notices for new third-party dependencies.
