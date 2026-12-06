#!/usr/bin/env python3
"""Export restoration models whose strength is a model input ("dial models").

Each exported ONNX graph takes the frame plus one or two scalar dials that
AMD-VE binds to the matching stage's `strength` parameter at run time, so a
slider changes the result without recompiling the model.

    input   "input": float32 [1, 3, H, W], RGB in 0..1 (H and W dynamic)
    dials   float32 [1], 0..1, named after the stage they belong to
    output  "output": float32 [1, 3, H * scale, W * scale], RGB in 0..1

| --model          | Dial input(s)                      | Weights (official release files)                    |
| ---------------- | ---------------------------------- | --------------------------------------------------- |
| realesr-general  | denoise_strength                   | realesr-general-x4v3.pth + realesr-general-wdn-x4v3.pth |
| mm-realsr        | denoise_strength, deblur_strength  | MMRealSRGAN.pth (or MMRealSRNet.pth)                |
| ffdnet           | denoise_strength                   | ffdnet_color.pth                                    |
| drunet           | denoise_strength                   | drunet_color.pth                                    |
| fbcnn            | restore_compression_strength       | fbcnn_color.pth                                     |

File names the app's model catalog expects in ~/.local/share/ave/models/downloaded/:
  realesr-general-x4v3-dial.onnx, mm-realsr-x4-dial.onnx, ffdnet-color-dial.onnx,
  drunet-color-dial.onnx, fbcnn-color-dial.onnx

Sources of the weights:
  https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0   (BSD-3-Clause)
  https://github.com/TencentARC/MM-RealSR/releases/tag/v1.0.0    (BSD-3-Clause)
  https://github.com/cszn/KAIR/releases/tag/v1.0                 (MIT)
  https://github.com/jiaxi-jiang/FBCNN/releases/tag/v1.0         (Apache-2.0)

The network definitions below follow those repositories so the released
state dicts load unchanged; no checkout of them is needed.

Requirements: Python 3.10+ with torch, numpy and onnx (onnxruntime too for
--verify). A CPU-only torch is enough.

Example
  python3 export_dial_models.py --model ffdnet --weights ~/dl/ffdnet_color.pth \
      --out ~/.local/share/ave/models/downloaded/ffdnet-color-dial.onnx --verify
"""
import argparse
from pathlib import Path

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F


# ── Helpers that must stay shape-dynamic in the exported graph ──────────
@torch.jit.script
def pad_edge_to_multiple(x: torch.Tensor, multiple: int) -> torch.Tensor:
    """Repeat the last row/column until H and W are multiples of `multiple`."""
    h = x.shape[2]
    w = x.shape[3]
    hp = ((h + multiple - 1) // multiple) * multiple
    wp = ((w + multiple - 1) // multiple) * multiple
    rows = torch.clamp(torch.arange(hp, device=x.device), max=h - 1)
    cols = torch.clamp(torch.arange(wp, device=x.device), max=w - 1)
    return x.index_select(2, rows).index_select(3, cols)


@torch.jit.script
def crop_like(y: torch.Tensor, ref: torch.Tensor) -> torch.Tensor:
    return y[:, :, : ref.shape[2], : ref.shape[3]]


def dial(value: torch.Tensor) -> torch.Tensor:
    """A dial input as a clamped [1, 1, 1, 1] tensor."""
    return value.reshape(1, 1, 1, 1).clamp(0.0, 1.0)


def load_state(path: Path) -> dict:
    state = torch.load(str(path), map_location="cpu", weights_only=True)
    for key in ("params_ema", "params", "state_dict"):
        if isinstance(state, dict) and key in state:
            return state[key]
    return state


# ── KAIR / FBCNN building blocks (same module layout as the originals) ──
def res_block(channels: int, bias: bool) -> nn.Module:
    class ResBlock(nn.Module):
        def __init__(self):
            super().__init__()
            self.res = nn.Sequential(
                nn.Conv2d(channels, channels, 3, 1, 1, bias=bias),
                nn.ReLU(inplace=False),
                nn.Conv2d(channels, channels, 3, 1, 1, bias=bias),
            )

        def forward(self, x):
            return x + self.res(x)

    return ResBlock()


class QFAttention(nn.Module):
    def __init__(self, channels: int):
        super().__init__()
        self.res = nn.Sequential(
            nn.Conv2d(channels, channels, 3, 1, 1),
            nn.ReLU(inplace=False),
            nn.Conv2d(channels, channels, 3, 1, 1),
        )

    def forward(self, x, gamma, beta):
        return x + gamma.unsqueeze(-1).unsqueeze(-1) * self.res(x) + beta.unsqueeze(-1).unsqueeze(-1)


# ── FFDNet (KAIR) ───────────────────────────────────────────────────────
class FFDNet(nn.Module):
    def __init__(self, in_nc=3, out_nc=3, nc=96, nb=12):
        super().__init__()
        layers = [nn.Conv2d(in_nc * 4 + 1, nc, 3, 1, 1), nn.ReLU(inplace=False)]
        for _ in range(nb - 2):
            layers += [nn.Conv2d(nc, nc, 3, 1, 1), nn.ReLU(inplace=False)]
        layers.append(nn.Conv2d(nc, out_nc * 4, 3, 1, 1))
        self.model = nn.Sequential(*layers)


class FFDNetDial(nn.Module):
    """denoise_strength 0..1 -> assumed noise sigma 0..max_sigma (of 255)."""

    def __init__(self, net: FFDNet, max_sigma: float):
        super().__init__()
        self.net = net
        self.max_sigma = max_sigma / 255.0

    def forward(self, x, denoise_strength):
        padded = pad_edge_to_multiple(x, 2)
        y = F.pixel_unshuffle(padded, 2)
        sigma = torch.ones_like(y[:, :1]) * (dial(denoise_strength) * self.max_sigma)
        y = self.net.model(torch.cat((y, sigma), 1))
        return crop_like(F.pixel_shuffle(y, 2), x).clamp(0.0, 1.0)


# ── DRUNet (KAIR UNetRes) ───────────────────────────────────────────────
class UNetRes(nn.Module):
    def __init__(self, in_nc=4, out_nc=3, nc=(64, 128, 256, 512), nb=4, bias=False):
        super().__init__()
        self.m_head = nn.Conv2d(in_nc, nc[0], 3, 1, 1, bias=bias)
        self.m_down1 = nn.Sequential(*[res_block(nc[0], bias) for _ in range(nb)],
                                     nn.Conv2d(nc[0], nc[1], 2, 2, 0, bias=bias))
        self.m_down2 = nn.Sequential(*[res_block(nc[1], bias) for _ in range(nb)],
                                     nn.Conv2d(nc[1], nc[2], 2, 2, 0, bias=bias))
        self.m_down3 = nn.Sequential(*[res_block(nc[2], bias) for _ in range(nb)],
                                     nn.Conv2d(nc[2], nc[3], 2, 2, 0, bias=bias))
        self.m_body = nn.Sequential(*[res_block(nc[3], bias) for _ in range(nb)])
        self.m_up3 = nn.Sequential(nn.ConvTranspose2d(nc[3], nc[2], 2, 2, 0, bias=bias),
                                   *[res_block(nc[2], bias) for _ in range(nb)])
        self.m_up2 = nn.Sequential(nn.ConvTranspose2d(nc[2], nc[1], 2, 2, 0, bias=bias),
                                   *[res_block(nc[1], bias) for _ in range(nb)])
        self.m_up1 = nn.Sequential(nn.ConvTranspose2d(nc[1], nc[0], 2, 2, 0, bias=bias),
                                   *[res_block(nc[0], bias) for _ in range(nb)])
        self.m_tail = nn.Conv2d(nc[0], out_nc, 3, 1, 1, bias=bias)

    def forward(self, x0):
        x1 = self.m_head(x0)
        x2 = self.m_down1(x1)
        x3 = self.m_down2(x2)
        x4 = self.m_down3(x3)
        x = self.m_body(x4)
        x = self.m_up3(x + x4)
        x = self.m_up2(x + x3)
        x = self.m_up1(x + x2)
        return self.m_tail(x + x1)


class DRUNetDial(nn.Module):
    """denoise_strength 0..1 -> noise level map 0..max_sigma (of 255)."""

    def __init__(self, net: UNetRes, max_sigma: float):
        super().__init__()
        self.net = net
        self.max_sigma = max_sigma / 255.0

    def forward(self, x, denoise_strength):
        padded = pad_edge_to_multiple(x, 8)
        sigma = torch.ones_like(padded[:, :1]) * (dial(denoise_strength) * self.max_sigma)
        y = self.net(torch.cat((padded, sigma), 1))
        return crop_like(y, x).clamp(0.0, 1.0)


# ── FBCNN ───────────────────────────────────────────────────────────────
class FBCNN(nn.Module):
    def __init__(self, in_nc=3, out_nc=3, nc=(64, 128, 256, 512), nb=4):
        super().__init__()
        self.nb = nb
        self.m_head = nn.Conv2d(in_nc, nc[0], 3, 1, 1)
        self.m_down1 = nn.Sequential(*[res_block(nc[0], True) for _ in range(nb)], nn.Conv2d(nc[0], nc[1], 2, 2, 0))
        self.m_down2 = nn.Sequential(*[res_block(nc[1], True) for _ in range(nb)], nn.Conv2d(nc[1], nc[2], 2, 2, 0))
        self.m_down3 = nn.Sequential(*[res_block(nc[2], True) for _ in range(nb)], nn.Conv2d(nc[2], nc[3], 2, 2, 0))
        self.m_body_encoder = nn.Sequential(*[res_block(nc[3], True) for _ in range(nb)])
        self.m_body_decoder = nn.Sequential(*[res_block(nc[3], True) for _ in range(nb)])
        self.m_up3 = nn.ModuleList([nn.ConvTranspose2d(nc[3], nc[2], 2, 2, 0), *[QFAttention(nc[2]) for _ in range(nb)]])
        self.m_up2 = nn.ModuleList([nn.ConvTranspose2d(nc[2], nc[1], 2, 2, 0), *[QFAttention(nc[1]) for _ in range(nb)]])
        self.m_up1 = nn.ModuleList([nn.ConvTranspose2d(nc[1], nc[0], 2, 2, 0), *[QFAttention(nc[0]) for _ in range(nb)]])
        self.m_tail = nn.Conv2d(nc[0], out_nc, 3, 1, 1)
        # The released weights also hold `qf_pred` (the network's own quality
        # guess). The dial replaces it, so it is not part of this graph.
        self.qf_embed = nn.Sequential(nn.Linear(1, 512), nn.ReLU(), nn.Linear(512, 512), nn.ReLU(),
                                      nn.Linear(512, 512), nn.ReLU())
        self.to_gamma_3 = nn.Sequential(nn.Linear(512, nc[2]), nn.Sigmoid())
        self.to_beta_3 = nn.Sequential(nn.Linear(512, nc[2]), nn.Tanh())
        self.to_gamma_2 = nn.Sequential(nn.Linear(512, nc[1]), nn.Sigmoid())
        self.to_beta_2 = nn.Sequential(nn.Linear(512, nc[1]), nn.Tanh())
        self.to_gamma_1 = nn.Sequential(nn.Linear(512, nc[0]), nn.Sigmoid())
        self.to_beta_1 = nn.Sequential(nn.Linear(512, nc[0]), nn.Tanh())

    def forward(self, x, qf_input):
        x1 = self.m_head(x)
        x2 = self.m_down1(x1)
        x3 = self.m_down2(x2)
        x4 = self.m_down3(x3)
        x = self.m_body_decoder(self.m_body_encoder(x4))
        # The first layer is Linear(1, 512) on a single number. It is written
        # as a multiply: MIGraphX's GPU compile aborts in simplify_reshapes
        # (find_reshape_dot) on a MatMul whose input is a reshaped [1, 1] tensor.
        first = self.qf_embed[0]
        emb = qf_input * first.weight.reshape(1, -1) + first.bias
        for layer in list(self.qf_embed)[1:]:
            emb = layer(emb)
        x = self.m_up3[0](x + x4)
        gamma, beta = self.to_gamma_3(emb), self.to_beta_3(emb)
        for i in range(self.nb):
            x = self.m_up3[i + 1](x, gamma, beta)
        x = self.m_up2[0](x + x3)
        gamma, beta = self.to_gamma_2(emb), self.to_beta_2(emb)
        for i in range(self.nb):
            x = self.m_up2[i + 1](x, gamma, beta)
        x = self.m_up1[0](x + x2)
        gamma, beta = self.to_gamma_1(emb), self.to_beta_1(emb)
        for i in range(self.nb):
            x = self.m_up1[i + 1](x, gamma, beta)
        return self.m_tail(x + x1)


class FBCNNDial(nn.Module):
    """restore_compression_strength 0..1 -> assumed JPEG quality 95..10.

    FBCNN's quality input is 1 - QF / 100, so a higher value treats the frame
    as more heavily compressed and removes more.
    """

    QF_WEAK, QF_STRONG = 95.0, 10.0

    def __init__(self, net: FBCNN):
        super().__init__()
        self.net = net

    def forward(self, x, restore_compression_strength):
        s = dial(restore_compression_strength).reshape(1, 1)
        qf = self.QF_WEAK + (self.QF_STRONG - self.QF_WEAK) * s
        padded = pad_edge_to_multiple(x, 8)
        y = self.net(padded, 1.0 - qf / 100.0)
        return crop_like(y, x).clamp(0.0, 1.0)


# ── Real-ESRGAN general x4v3 with the official denoise-strength blend ───
class SRVGGDenoiseBlend(nn.Module):
    """realesr-general-x4v3 and its -wdn twin as one graph.

    Real-ESRGAN's `-dn` option blends the two checkpoints' weights:
    W = s * W_general + (1 - s) * W_wdn. The graph does exactly that at run
    time: every layer builds its kernel as W_wdn + s * (W_general - W_wdn)
    (a few thousand multiply-adds) and then runs one ordinary convolution, so
    the dial costs nothing per pixel. Running both constant kernels as one
    convolution with twice the output channels gives the same picture but
    doubles the arithmetic: on an RX 7900 GRE at 960x540 that was 54 ms a
    frame against 29 ms for this form.
    """

    def __init__(self, general: dict, wdn: dict, num_feat=64, num_conv=32, upscale=4):
        super().__init__()
        self.upscale = upscale
        conv_indices = [0] + [2 + 2 * i for i in range(num_conv)] + [2 + 2 * num_conv]
        self.num_layers = len(conv_indices)
        for n, idx in enumerate(conv_indices):
            w_wdn, b_wdn = wdn[f"body.{idx}.weight"], wdn[f"body.{idx}.bias"]
            w_gen, b_gen = general[f"body.{idx}.weight"], general[f"body.{idx}.bias"]
            self.register_buffer(f"weight_base_{n}", w_wdn.clone())
            self.register_buffer(f"weight_delta_{n}", (w_gen - w_wdn).clone())
            self.register_buffer(f"bias_base_{n}", b_wdn.clone())
            self.register_buffer(f"bias_delta_{n}", (b_gen - b_wdn).clone())
            if n < self.num_layers - 1:  # every conv but the last is followed by a PReLU
                a_wdn, a_gen = wdn[f"body.{idx + 1}.weight"], general[f"body.{idx + 1}.weight"]
                self.register_buffer(f"slope_base_{n}", a_wdn.reshape(1, -1, 1, 1).clone())
                self.register_buffer(f"slope_delta_{n}", (a_gen - a_wdn).reshape(1, -1, 1, 1).clone())
        assert num_feat == self.weight_base_0.shape[0]

    def forward(self, x, denoise_strength):
        s = dial(denoise_strength)
        y = x
        for n in range(self.num_layers):
            weight = getattr(self, f"weight_base_{n}") + s * getattr(self, f"weight_delta_{n}")
            bias = getattr(self, f"bias_base_{n}") + s.reshape(1) * getattr(self, f"bias_delta_{n}")
            y = F.conv2d(y, weight, bias, padding=1)
            if n < self.num_layers - 1:
                slope = getattr(self, f"slope_base_{n}") + s * getattr(self, f"slope_delta_{n}")
                y = torch.relu(y) - slope * torch.relu(-y)  # PReLU with a blended slope
        y = F.pixel_shuffle(y, self.upscale)
        return (y + F.interpolate(x, scale_factor=float(self.upscale), mode="nearest")).clamp(0.0, 1.0)


# ── MM-RealSR ───────────────────────────────────────────────────────────
class ResidualDenseBlock(nn.Module):
    def __init__(self, nf=64, gc=32):
        super().__init__()
        self.conv1 = nn.Conv2d(nf, gc, 3, 1, 1)
        self.conv2 = nn.Conv2d(nf + gc, gc, 3, 1, 1)
        self.conv3 = nn.Conv2d(nf + 2 * gc, gc, 3, 1, 1)
        self.conv4 = nn.Conv2d(nf + 3 * gc, gc, 3, 1, 1)
        self.conv5 = nn.Conv2d(nf + 4 * gc, nf, 3, 1, 1)
        self.lrelu = nn.LeakyReLU(0.2, inplace=False)

    def forward(self, x):
        x1 = self.lrelu(self.conv1(x))
        x2 = self.lrelu(self.conv2(torch.cat((x, x1), 1)))
        x3 = self.lrelu(self.conv3(torch.cat((x, x1, x2), 1)))
        x4 = self.lrelu(self.conv4(torch.cat((x, x1, x2, x3), 1)))
        x5 = self.conv5(torch.cat((x, x1, x2, x3, x4), 1))
        return x5 * 0.2 + x


class RRDB(nn.Module):
    def __init__(self, nf=64, gc=32):
        super().__init__()
        self.rdb1 = ResidualDenseBlock(nf, gc)
        self.rdb2 = ResidualDenseBlock(nf, gc)
        self.rdb3 = ResidualDenseBlock(nf, gc)

    def forward(self, x):
        return self.rdb3(self.rdb2(self.rdb1(x))) * 0.2 + x


class AffineModulate(nn.Module):
    def __init__(self, degradation_dim=512, num_feat=64):
        super().__init__()
        hidden = (degradation_dim + num_feat * 2) // 2
        self.fc = nn.Sequential(nn.Linear(degradation_dim, hidden), nn.ReLU(), nn.Linear(hidden, hidden), nn.ReLU(),
                                nn.Linear(hidden, num_feat * 2))

    def forward(self, x, d):
        d = self.fc(d)
        gamma, beta = torch.chunk(d.reshape(1, -1, 1, 1), 2, dim=1)
        return (1 + gamma) * x + beta


class MMRRDBNet(nn.Module):
    """MMRRDBNet_test with both degradation degrees supplied by the caller.

    The released weights also hold `de_net`, which estimates the degrees
    from the image; with both dials given it is never used, so it is left
    out of the graph.
    """

    def __init__(self, num_feat=64, num_block=23, num_grow_ch=32):
        super().__init__()
        self.conv_first = nn.Conv2d(3, num_feat, 3, 1, 1)
        self.body = nn.ModuleList([RRDB(num_feat, num_grow_ch) for _ in range(num_block)])
        self.am_list = nn.ModuleList([AffineModulate(512, num_feat) for _ in range(num_block)])
        self.conv_body = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_up1 = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_up2 = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_hr = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_last = nn.Conv2d(num_feat, 3, 3, 1, 1)
        self.lrelu = nn.LeakyReLU(0.2, inplace=False)
        self.dd_embed = nn.Sequential(nn.Linear(2, 512), nn.ReLU())

    def forward(self, x, degrees):
        feat = self.conv_first(x)
        res = feat
        emb = self.dd_embed(degrees)
        for block, modulate in zip(self.body, self.am_list):
            feat = modulate(block(feat), emb)
        feat = res + self.conv_body(feat)
        feat = self.lrelu(self.conv_up1(F.interpolate(feat, scale_factor=2.0, mode="nearest")))
        feat = self.lrelu(self.conv_up2(F.interpolate(feat, scale_factor=2.0, mode="nearest")))
        return self.conv_last(self.lrelu(self.conv_hr(feat)))


class MMRealSRDial(nn.Module):
    """The network's degrees are ordered (blur, noise); see the official demo."""

    def __init__(self, net: MMRRDBNet):
        super().__init__()
        self.net = net

    def forward(self, x, denoise_strength, deblur_strength):
        degrees = torch.cat((dial(deblur_strength).reshape(1, 1), dial(denoise_strength).reshape(1, 1)), 1)
        return self.net(x, degrees).clamp(0.0, 1.0)


# ── Model table ─────────────────────────────────────────────────────────
def build(model: str, weights: list, max_sigma: float):
    """Returns (module, dial input names, scale)."""
    if model == "ffdnet":
        net = FFDNet()
        net.load_state_dict(load_state(weights[0]), strict=True)
        return FFDNetDial(net, max_sigma), ["denoise_strength"], 1
    if model == "drunet":
        state = load_state(weights[0])
        net = UNetRes(bias="m_head.bias" in state)
        net.load_state_dict(state, strict=True)
        return DRUNetDial(net, max_sigma), ["denoise_strength"], 1
    if model == "fbcnn":
        state = {k: v for k, v in load_state(weights[0]).items() if not k.startswith("qf_pred.")}
        net = FBCNN()
        net.load_state_dict(state, strict=True)
        return FBCNNDial(net), ["restore_compression_strength"], 1
    if model == "realesr-general":
        if len(weights) != 2:
            raise SystemExit("realesr-general needs two --weights: realesr-general-x4v3.pth realesr-general-wdn-x4v3.pth")
        return SRVGGDenoiseBlend(load_state(weights[0]), load_state(weights[1])), ["denoise_strength"], 4
    if model == "mm-realsr":
        state = {k: v for k, v in load_state(weights[0]).items() if not k.startswith("de_net.")}
        net = MMRRDBNet()
        net.load_state_dict(state, strict=True)
        return MMRealSRDial(net), ["denoise_strength", "deblur_strength"], 4
    raise SystemExit(f"unknown model: {model}")


def verify(onnx_path: Path, module: nn.Module, dials: list, scale: int) -> None:
    import onnxruntime as ort

    session = ort.InferenceSession(str(onnx_path), providers=["CPUExecutionProvider"])
    rng = np.random.default_rng(7)
    worst = 0.0
    # An odd size exercises the padding, and differs from the export size.
    for (h, w), value in (((52, 76), 0.0), ((45, 67), 0.35), ((64, 64), 1.0)):
        x = rng.random((1, 3, h, w), dtype=np.float32)
        feeds = {"input": x}
        # A different value per dial, so two swapped dials cannot pass.
        values = [abs(value - 0.6 * i) for i in range(len(dials))]
        feeds.update({name: np.array([v], np.float32) for name, v in zip(dials, values)})
        got = session.run(None, feeds)[0]
        with torch.no_grad():
            want = module(torch.from_numpy(x), *[torch.tensor([v], dtype=torch.float32) for v in values]).numpy()
        if got.shape != (1, 3, h * scale, w * scale):
            raise SystemExit(f"verify: wrong output shape {got.shape} for input {h}x{w}")
        worst = max(worst, float(np.abs(got - want).max()))
    print(f"verify: ONNX Runtime vs PyTorch max abs diff {worst:.2e} over 3 sizes and dial values")
    if worst > 2e-3:
        raise SystemExit("verify: mismatch between ONNX and PyTorch")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--model", required=True,
                        choices=["realesr-general", "mm-realsr", "ffdnet", "drunet", "fbcnn"])
    parser.add_argument("--weights", required=True, nargs="+", type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--max-sigma", type=float, default=50.0,
                        help="noise level (of 255) that denoise_strength 1.0 stands for (ffdnet, drunet)")
    parser.add_argument("--opset", type=int, default=17)
    parser.add_argument("--verify", action="store_true", help="compare the ONNX file with PyTorch on CPU")
    args = parser.parse_args()

    module, dials, scale = build(args.model, args.weights, args.max_sigma)
    module.eval()
    for p in module.parameters():
        p.requires_grad_(False)

    example = (torch.rand(1, 3, 48, 72),) + tuple(torch.tensor([0.5]) for _ in dials)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with torch.no_grad():
        torch.onnx.export(
            module,
            example,
            str(args.out),
            input_names=["input"] + dials,
            output_names=["output"],
            dynamic_axes={"input": {2: "height", 3: "width"}, "output": {2: "out_height", 3: "out_width"}},
            opset_version=args.opset,
            do_constant_folding=True,
            dynamo=False,
        )
    print(f"wrote {args.out} ({args.out.stat().st_size / 1e6:.1f} MB), dials: {', '.join(dials)}, scale {scale}x")
    if args.verify:
        verify(args.out, module, dials, scale)


if __name__ == "__main__":
    main()
