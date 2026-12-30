"""Host-only converter for local, trusted inputs. No runtime imports on the board."""
import argparse
import hashlib
from importlib.metadata import version
import json
from pathlib import Path
import tempfile


def checked(operation, **kwargs):
    result = operation(**kwargs)
    if result not in (0, None):
        raise RuntimeError(f"{operation.__name__} failed ({result})")


def convert(args, model):
    if version("rkllm-toolkit") != "1.2.3":
        raise ValueError("expected rkllm-toolkit 1.2.3")
    from rkllm.api import RKLLM
    llm = RKLLM()
    checked(llm.load_huggingface, model=str(args.source.resolve()), device=args.device)
    checked(llm.build, do_quantization=True, quantized_dtype="w8a8", quantized_algorithm="normal",
            optimization_level=1, target_platform=args.platform, num_npu_core=1, max_context=4096,
            dataset=str(args.dataset.resolve()))
    checked(llm.export_rkllm, export_path=str(model))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path, help="local Hugging Face model directory")
    p.add_argument("--device", choices=("cpu", "cuda"), default="cpu")
    p.add_argument("--dataset", type=Path, required=True, help="RKLLM calibration JSON")
    p.add_argument("--platform", choices=("rk3588", "rk3576"), default="rk3588")
    p.add_argument("--name", required=True)
    p.add_argument("--revision", type=int, required=True)
    p.add_argument("--notice", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args(argv)
    if not args.name.strip() or args.revision < 1:
        p.error("expected a model identifier and positive revision")
    if args.output.exists() or args.output.is_symlink():
        p.error("select a new output directory")
    notice = args.notice.read_bytes()
    if not notice.strip():
        p.error("empty NOTICE")
    if not (args.source / "config.json").is_file():
        p.error("expected a local model with config.json")
    rows = json.loads(args.dataset.read_text(encoding="utf-8"))
    if not isinstance(rows, list) or not rows or not all(
            isinstance(row, dict) and all(isinstance(row.get(k), str) and row[k].strip()
                                         for k in ("input", "target")) for row in rows):
        p.error("expected nonempty input/target pairs")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
        bundle = Path(temp) / "bundle"
        bundle.mkdir()
        model = bundle / "model.rkllm"
        convert(args, model.resolve())
        if not model.stat().st_size:
            raise ValueError("empty model")
        sha = hashlib.sha256()
        with model.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1 << 20), b""):
                sha.update(chunk)
        manifest = {
            "model": args.name, "revision": args.revision, "platform": args.platform,
            "runtime": "1.2.3", "npu_cores": 1, "dtype": "w8a8",
            "artifacts": {model.name: {"bytes": model.stat().st_size, "sha256": sha.hexdigest()}},
        }
        (bundle / "NOTICE").write_bytes(notice)
        (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        bundle.rename(args.output)


if __name__ == "__main__":
    main()
