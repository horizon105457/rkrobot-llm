# Host conversion for RK3588

Use a separate development environment with RKLLM-Toolkit 1.2.3. Run in a
scratch directory outside the checkout. Supply a trusted, fully local
Hugging Face model and tokenizer and an RKLLM JSON calibration array.
Each item has string fields "input" (including the prompt template) and
"target". Use representative examples cleared for local processing.

```sh
python3 /path/to/host/convert.py ./text-checkpoint --dataset samples.json \
  --name local-text --revision 1 --notice NOTICE --output bundles/text-1
```

CPU is the default conversion device. Use --device cuda for a compatible
GPU environment. Conversion uses W8A8, normal quantization, one NPU core
and a 4096-token context. Only the text model is exported.

The new folder contains model.rkllm, manifest.json and NOTICE. Record
provenance, conversion details and license terms in NOTICE. Increment the
revision and select a fresh output for each change. Verify with the
target's --check before testing generation on real hardware.

Run `python3 -B -m unittest discover -s host` from the repository root for
the offline adapter tests with a simulated SDK. Keep the model, input data,
vendor tools and calibration corpus out of Git and the runtime package.
