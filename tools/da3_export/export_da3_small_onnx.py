#!/usr/bin/env python3
"""Export Depth Anything 3 Small to a static, single-view ONNX graph for MiGraphX.

The published DA3 ONNX builds are any-view graphs (5-D input) that MiGraphX
cannot parse. This script exports the official PyTorch weights at one fixed
resolution as a plain image -> disparity model:

    input  "pixel_values": float32 [1, 3, H, W], ImageNet-normalized RGB
    output "disparity":    float32 [1, 1, H, W], 1 / depth (near = high)

Requirements
  * Depth Anything 3 source (https://github.com/ByteDance-Seed/Depth-Anything-3)
    with da3_onnx_export.patch from this folder applied (git apply).
  * DA3-SMALL weights: config.json + model.safetensors from
    https://huggingface.co/depth-anything/DA3-SMALL
  * Python 3.10+ with torch, einops, omegaconf, addict, numpy, safetensors, onnx
    (onnxruntime too when --verify-rgb is used). A CPU-only torch is enough.

Example
  python3 export_da3_small_onnx.py --src ~/src/Depth-Anything-3 \
      --weights ~/dl/DA3-SMALL/model.safetensors \
      --out ~/.local/share/ave/models/downloaded/depth-anything-3-small-392x700.onnx
"""
import argparse
import sys
from pathlib import Path

import numpy as np
import torch
import torch.nn as nn

PATCH_MARKER = "ONNX/MIGraphX: no ScatterND"
IMAGENET_MEAN = np.array([0.485, 0.456, 0.406], np.float32).reshape(3, 1, 1)
IMAGENET_STD = np.array([0.229, 0.224, 0.225], np.float32).reshape(3, 1, 1)

# aten::cartesian_prod has no ONNX symbolic. DA3 only uses the 2-input form
# for its RoPE position grid, which is an "ij" meshgrid flattened to [N, 2].
_orig_cartesian_prod = torch.cartesian_prod


def _cartesian_prod(*tensors):
    if len(tensors) != 2:
        return _orig_cartesian_prod(*tensors)
    a, b = tensors
    return torch.stack(torch.meshgrid(a, b, indexing="ij"), dim=-1).reshape(-1, 2)


torch.cartesian_prod = _cartesian_prod


def build_model(src_root: Path, weights: Path) -> nn.Module:
    vit = src_root / "src" / "depth_anything_3" / "model" / "dinov2" / "vision_transformer.py"
    if not vit.is_file():
        sys.exit(f"error: {vit} not found; --src must point at a Depth-Anything-3 checkout")
    if PATCH_MARKER not in vit.read_text():
        patch = Path(__file__).resolve().parent / "da3_onnx_export.patch"
        sys.exit(f"error: the DA3 checkout is unpatched; run: git -C {src_root} apply {patch}")

    sys.path.insert(0, str(src_root / "src"))
    from depth_anything_3.cfg import create_object, load_config
    from depth_anything_3.registry import MODEL_REGISTRY
    from safetensors.torch import load_file

    model = create_object(load_config(MODEL_REGISTRY["da3-small"]))
    state = {k[len("model."):]: v for k, v in load_file(str(weights)).items() if k.startswith("model.")}
    missing, unexpected = model.load_state_dict(state, strict=False)
    # The checkpoint omits three intermediate levels of the auxiliary ray head,
    # which the depth output never reads. Anything else missing is an error.
    real_missing = [k for k in missing if not k.startswith("head.scratch.output_conv2_aux.")]
    if real_missing or unexpected:
        sys.exit(f"error: weight mismatch; missing={real_missing[:8]} unexpected={unexpected[:8]}")
    return model.eval()


class MonoDisparity(nn.Module):
    def __init__(self, net: nn.Module):
        super().__init__()
        self.net = net

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        h, w = x.shape[-2], x.shape[-1]
        feats, _ = self.net.backbone(x.unsqueeze(1), cam_token=None, export_feat_layers=[])
        depth = self.net.head(feats, h, w, patch_start_idx=0)["depth"].reshape(1, 1, h, w)
        return 1.0 / depth.clamp_min(1e-6)


def verify(onnx_path: Path, wrapper: nn.Module, rgb_path: Path, width: int, height: int) -> None:
    import onnxruntime as ort

    rgb = np.fromfile(rgb_path, np.uint8)
    if rgb.size != width * height * 3:
        sys.exit(f"error: {rgb_path} is not a raw rgb24 frame of {width}x{height}")
    x = ((rgb.reshape(height, width, 3).transpose(2, 0, 1).astype(np.float32) / 255.0)
         - IMAGENET_MEAN) / IMAGENET_STD
    x = x[None]
    with torch.no_grad():
        ref = wrapper(torch.from_numpy(x)).numpy()
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = torch.get_num_threads()
    got = ort.InferenceSession(str(onnx_path), opts, providers=["CPUExecutionProvider"]).run(
        None, {"pixel_values": x})[0]
    diff = float(np.abs(got - ref).max())
    corr = float(np.corrcoef(got.ravel(), ref.ravel())[0, 1])
    print(f"verify: max abs diff {diff:.3e}, correlation {corr:.8f}")
    if diff > 1e-3 * max(float(np.abs(ref).max()), 1e-6) or corr < 0.9999:
        sys.exit("error: ONNX output does not match PyTorch")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", type=Path, required=True, help="patched Depth-Anything-3 checkout")
    ap.add_argument("--weights", type=Path, required=True, help="DA3-SMALL model.safetensors")
    ap.add_argument("--out", type=Path, required=True, help="output .onnx path")
    ap.add_argument("--width", type=int, default=700, help="model input width (multiple of 14)")
    ap.add_argument("--height", type=int, default=392, help="model input height (multiple of 14)")
    ap.add_argument("--opset", type=int, default=17)
    ap.add_argument("--threads", type=int, default=6, help="CPU threads for torch")
    ap.add_argument("--verify-rgb", type=Path, help="raw rgb24 frame (WxH) to compare ONNX vs PyTorch")
    args = ap.parse_args()
    if args.width % 14 or args.height % 14:
        sys.exit("error: --width and --height must be multiples of 14")

    torch.set_num_threads(args.threads)
    wrapper = MonoDisparity(build_model(args.src, args.weights)).eval()
    dummy = torch.randn(1, 3, args.height, args.width)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with torch.no_grad():
        torch.onnx.export(
            wrapper,
            (dummy,),
            str(args.out),
            input_names=["pixel_values"],
            output_names=["disparity"],
            opset_version=args.opset,
            do_constant_folding=True,
            dynamo=False,
        )
    print(f"wrote {args.out} ({args.out.stat().st_size / 1e6:.1f} MB)")
    if args.verify_rgb:
        verify(args.out, wrapper, args.verify_rgb, args.width, args.height)


if __name__ == "__main__":
    main()
