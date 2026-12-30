# RKRobot LLM for RK3588 and RK3576

Use --platform rk3576 with host/convert.py for RK3576. The converter defaults
to rk3588, including RK3588S. The service and --check read the running device
tree and reject missing, unknown or incompatible targets before opening the NPU.
For offline checks expose the target's NUL-separated compatible property under
/sys/firmware/devicetree/base. RK3576 hardware execution remains unverified.

This repository maintains the text service, client and host conversion tools.
The ARM64 package contains the service and client. Products supply the model
bundle and deployment configuration separately. See [host conversion](host/README.md),
[package provenance](debian/copyright) and [contributing](CONTRIBUTING.md).

## License

Original project code, including prior project imports, is licensed under
[Apache-2.0](LICENSE). See [package notices](debian/copyright).
This grant covers project-owned code only. Obtain SDKs and runtimes from
their upstream providers under their own terms. Models and datasets require
separate permission. Check the notices shipped with each package version.

## Build the ARM64 package

From a clean [RoboForge](https://github.com/horizon105457/RoboForge)
checkout whose `full` product selects this source
revision, review the RKLLM terms below and the product's prerequisites.
Run the following commands at the RoboForge repository root.

```sh
./build.sh prepare full
./build.sh build full rkrobot-llm
```

This builds the package and its prerequisites without creating an image.
RoboForge fetches its selected commit, so edits in a separate service
checkout do not affect this build. No model or NPU device is required.
Review source, binaries and notices together before publishing. Keep the
SDK, models and build caches out of release assets.

## Development

Run `make check` with a C++17 compiler and OpenSSL development headers for
the offline service and client tests. The client uses a temporary Unix socket.
The Debian engine test additionally requires the RKLLM 1.2.3 header. In the source checkout, see
`host/README.md` for conversion and run
`python3 -B -m unittest discover -s host` to exercise the converter with a
simulated SDK. Keep the host toolkit, calibration data and model weights
outside the package.

## Runtime

Build with the matching Rockchip RKLLM 1.2.3 headers and runtime.
The service links the separately installed librkllmrt.so. Preserve the
[upstream terms and MIT notices](https://gitee.com/airockchip/rknn-llm/blob/f7df8e5de9b40dc7aaa66194cf14d4895aaf159a/LICENSE)
when redistributing the runtime. Check model and toolkit terms separately.

The package is disabled on installation. Set model_dir in /etc/rkrobot-llm/config.yaml
to a trusted, read-only directory containing model.rkllm and manifest.json.
Use a new versioned directory for each release. Example manifest schema
(replace the artifact length, digest and model metadata before use):

```json
{"model":"local-text","revision":1,"platform":"rk3588","dtype":"w8a8","runtime":"1.2.3","npu_cores":1,
 "artifacts":{"model.rkllm":{"bytes":1,"sha256":"REPLACE_WITH_LOWERCASE_SHA256"}}}
```

The NPU core count describes conversion. CPU indices in the YAML only select
runtime workers. Verify the configuration and artifact without initializing the NPU.

```sh
/opt/rkrobot-llm/bin/rkrobot-llm --check --model-dir /absolute/path
```

Select that directory and start or restart `rkrobot-llm.service`. Restore the prior
directory and restart for rollback. Keep the selected files immutable during
verification and operation. The model manifest is an integrity record, not a signature.

Members of rkrobot-llm can access HTTP over /run/rkrobot/llm/llm.sock.
GET /health and /v1/models report the loaded model. POST /v1/chat/completions
supports text, one synchronous request at a time. Stop the unit to release
model memory. No TCP listener or automatic model download is provided.
