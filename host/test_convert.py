"""Offline test of export, validation and publication without a vendor SDK."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import convert


class ExportTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.out = self.root / "release"
        (self.root / "notice").write_text("fixture")
        self.args = ["--name", "test", "--revision", "2", "--notice", str(self.root / "notice"),
                     "--output", str(self.out)]
        api = Mock()
        self.tool = Mock()
        self.tool.build.return_value = 0
        self.name = "model.rkllm"
        self.dataset = self.root / "data.json"
        self.dataset.write_text('[{"input":"in","target":"out"}]')
        (self.root / "config.json").write_text("{}")
        self.args += [str(self.root), "--dataset", str(self.dataset)]
        api.RKLLM.return_value = self.tool
        self.tool.load_huggingface.return_value = 0
        self.tool.export_rkllm.side_effect = self.export
        modules = {"rkllm": Mock(), "rkllm.api": api}
        version = patch.object(convert, "version", return_value="1.2.3")
        version.start()
        self.addCleanup(version.stop)
        patcher = patch.dict(sys.modules, modules)
        patcher.start()
        self.addCleanup(patcher.stop)

    @staticmethod
    def export(export_path):
        Path(export_path).write_bytes(b"example")
        return 0

    def test_platform(self):
        with self.assertRaises(SystemExit), patch("sys.stderr"):
            convert.main(self.args + ["--platform", "unknown"])
        convert.main(self.args + ["--platform", "rk3576"])
        data = json.loads((self.out / "manifest.json").read_text())
        self.assertEqual(data["platform"], "rk3576")
        self.assertEqual(self.tool.build.call_args.kwargs["target_platform"], data["platform"])

    def test_bundle(self):
        convert.main(self.args)
        data = json.loads((self.out / "manifest.json").read_text())
        self.assertEqual(set(p.name for p in self.out.iterdir()), {"manifest.json", "NOTICE", self.name})
        self.assertEqual(data["artifacts"], {self.name: {
            "bytes": 7, "sha256": hashlib.sha256(b"example").hexdigest()}})
        self.assertEqual(data["revision"], 2)
        self.assertEqual(data["platform"], "rk3588")
        self.assertEqual(data["npu_cores"], 1)
        self.assertEqual((self.out / "NOTICE").read_text(), "fixture")
        with self.assertRaises(SystemExit), patch("sys.stderr"):
            convert.main(self.args)
        self.assertEqual(data["dtype"], "w8a8")
        self.assertEqual(self.tool.build.call_args.kwargs["quantized_dtype"], data["dtype"])
        self.assertEqual(self.tool.build.call_args.kwargs["num_npu_core"], data["npu_cores"])
        self.assertEqual(self.tool.build.call_args.kwargs["dataset"], str(self.dataset.resolve()))

    def test_empty_dataset(self):
        self.dataset.write_text("[]")
        with self.assertRaises(SystemExit), patch("sys.stderr"):
            convert.main(self.args)
        self.tool.load_huggingface.assert_not_called()

    def test_failed_export(self):
        self.tool.build.__name__ = "build"
        self.tool.build.return_value = 1
        with self.assertRaises(RuntimeError):
            convert.main(self.args)
        self.assertFalse(self.out.exists())
