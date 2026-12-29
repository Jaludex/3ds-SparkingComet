"""Offline CIA & authentic BT3 banner builder for 3ds-SparkingComet.

Extracts the already-layered Title Screen sprites (file ID 0x1C2) and optional
English title callout (file ID 0x8C55) from the user's legal USA SLUS-21678 ISO,
composites a 256x128 HOME Menu banner, and invokes `bannertool` + `makerom` to
produce a ready-to-install `.cia` without shipping copyrighted assets in Git.
"""

from __future__ import annotations

import pathlib
import shutil
import subprocess
import sys
import tempfile
import wave

import cook_audio
import cooker
import gs_tex

TITLE_ARC_FID = 0x01C2
TITLE_VOICE_FID = 0x8C55  # English Title Screen callout ("Dragon Ball Z: Budokai Tenkaichi 3!")
BANNER_W = 256
BANNER_H = 128


def runtime_base_dir() -> pathlib.Path:
    """Return the root directory containing bundled `bin/`, `payload/`, and `data/`."""
    if getattr(sys, "frozen", False):
        return pathlib.Path(sys.executable).resolve().parent
    return pathlib.Path(__file__).resolve().parent.parent


def find_bundled_tool(name: str) -> str | None:
    """Locate a native helper binary (`tex3ds`, `bannertool`, `makerom`, `smdhtool`)."""
    base = runtime_base_dir()
    exe_names = [f"{name}.exe", name] if sys.platform == "win32" else [name]
    search_dirs = [base / "bin", base / "_internal" / "bin"]
    if hasattr(sys, "_MEIPASS"):
        search_dirs.insert(0, pathlib.Path(sys._MEIPASS) / "bin")  # type: ignore[attr-defined]
    for d in search_dirs:
        for exe in exe_names:
            cand = d / exe
            if cand.is_file():
                return str(cand)
    found = shutil.which(name)
    if found:
        return found
    dkp = pathlib.Path("/opt/devkitpro/tools/bin") / name
    return str(dkp) if dkp.is_file() else None


def find_payload_file(filename: str, dev_fallback: pathlib.Path | None = None) -> pathlib.Path | None:
    """Locate a prebuilt payload file (`3ds-SparkingComet.elf`, `app.rsf`, `.smdh`, `banner.wav`)."""
    base = runtime_base_dir()
    candidates = [base / "payload" / filename, base / "_internal" / "payload" / filename]
    if hasattr(sys, "_MEIPASS"):
        candidates.insert(0, pathlib.Path(sys._MEIPASS) / "payload" / filename)  # type: ignore[attr-defined]
    if dev_fallback is not None:
        candidates.append(dev_fallback)
    for cand in candidates:
        if cand.is_file():
            return cand
    return None


def _extract_title_layers(
    iso_path: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> dict[str, object]:
    """Extract and crop the layered Title Screen sprites from 0x1C2 section 0."""
    from PIL import Image

    with cooker.DiscReader(iso_path=iso_path, extracted_dir=extracted_dir, force=force) as reader:
        arc, _ = reader.read_file_id(TITLE_ARC_FID)
    sec_spans = cooker.parse_pak(arc)
    if not sec_spans:
        raise ValueError("Title Screen archive 0x1C2 has no sections")
    s0_ofs, s0_sz = sec_spans[0]
    raw = cooker.bpe_decode(arc[s0_ofs : s0_ofs + s0_sz])
    res_spans = cooker.parse_pak(raw)
    if len(res_spans) < 10:
        raise ValueError(f"Unexpected Title Screen sub-span count: {len(res_spans)}")

    def _dec(idx: int) -> list[Image.Image]:
        ofs, sz = res_spans[idx]
        return [
            Image.frombytes("RGBA", (t.info.width, t.info.height), t.rgba)
            for t in gs_tex.decode_tex_file(raw[ofs : ofs + sz])
        ]

    # Authentic BT3 Title Screen sky backdrop assembled from res[00] (4x2 grid of 128x256 strips)
    bg_strips = _dec(0)
    if len(bg_strips) >= 8:
        full_sky = Image.new("RGBA", (128 * 4, 256 * 2))
        for i in range(8):
            full_sky.paste(bg_strips[i], ((i % 4) * 128, (i // 4) * 256))
        sky = full_sky.resize((BANNER_W, BANNER_H), Image.Resampling.LANCZOS)
    else:
        sky = Image.new("RGBA", (BANNER_W, BANNER_H), (255, 130, 210, 255))

    clouds = _dec(9)
    chars = _dec(1)
    orbs = _dec(2)
    logos = _dec(4)

    if len(clouds) >= 2:
        sky.alpha_composite(clouds[1].resize((BANNER_W, 84), Image.Resampling.LANCZOS), (0, 44))

    cloud_front = clouds[2] if len(clouds) >= 3 else Image.new("RGBA", (256, 64), (0, 0, 0, 0))
    orb_img = orbs[0] if orbs else Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    logo_img = logos[0] if logos else Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    return {
        "sky": sky.convert("RGB"),
        "cloud_front": cloud_front,
        "chars": chars,
        "orb": orb_img,
        "logo": logo_img,
    }


def _apply_ellipse_vignette(im, rx: float = 0.46, ry: float = 0.44, feather: float = 0.18):
    """Fade image alpha smoothly to 0 outside a centered ellipse so 3DS 3D banners have no hard square edges."""
    import math

    out = im.convert("RGBA")
    w, h = out.size
    px = out.load()
    cx, cy = (w - 1) * 0.5, (h - 1) * 0.5
    inv_rx = 1.0 / max(1.0, w * rx)
    inv_ry = 1.0 / max(1.0, h * ry)
    inner = max(0.05, 1.0 - feather)
    for y in range(h):
        dy = (y - cy) * inv_ry
        dy2 = dy * dy
        for x in range(w):
            dx = (x - cx) * inv_rx
            d = math.sqrt(dx * dx + dy2)
            if d >= 1.0:
                r, g, b, _ = px[x, y]
                px[x, y] = (r, g, b, 0)
            elif d > inner:
                t = (1.0 - d) / (1.0 - inner)
                # Smoothstep falloff
                s = t * t * (3.0 - 2.0 * t)
                r, g, b, a = px[x, y]
                px[x, y] = (r, g, b, int(a * s))
    return out


def _fit_rgba(im, w: int, h: int):
    """Crop transparent margins and fit centered into a power-of-2 RGBA canvas."""
    from PIL import Image

    bbox = im.getbbox()
    if bbox:
        im = im.crop(bbox)
    scale = min(w / max(1, im.width), h / max(1, im.height))
    nw = max(1, int(im.width * scale))
    nh = max(1, int(im.height * scale))
    resized = im.resize((nw, nh), Image.Resampling.LANCZOS)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    out.paste(resized, ((w - nw) // 2, (h - nh) // 2), resized)
    return out


def _crop_to_pow2(im, tw: int, th: int):
    """Crop transparent margins and fill a power-of-2 RGBA texture; returns (tex, native_w, native_h)."""
    from PIL import Image

    bbox = im.getbbox()
    if bbox:
        im = im.crop(bbox)
    cw, ch = im.size
    return im.resize((tw, th), Image.Resampling.LANCZOS), cw, ch


def _ps2_banner_plane(
    name: str,
    im,
    tw: int,
    th: int,
    alpha_mode: str,
    norm_x: float,
    norm_y: float,
    z: float,
    global_scale: float = 0.84,
) -> tuple:
    """Place a PS2 512x448 Title Screen sprite in 3DS HOME 3D space preserving exact 400x240 proportions."""
    import math

    cam_y, cam_z = 1.0, 44.786
    dz = cam_z - z
    view_h = 2.0 * dz * math.tan(math.radians(15.0))
    view_w = view_h * (400.0 / 240.0)
    tex, cw, ch = _crop_to_pow2(im, tw, th)
    pw = global_scale * (cw / 512.0) * view_w
    ph = global_scale * (ch / 448.0) * view_h
    cx = norm_x * (view_w * 0.5)
    cy = cam_y + norm_y * (view_h * 0.5)
    return (name, tex, alpha_mode, cx, cy, z, pw, ph)


def build_bt3_3d_banner_cgfx(
    iso_path: pathlib.Path,
    out_cgfx: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> pathlib.Path:
    """Build a multi-layer 3D CGFX/BCRES banner from BT3 Title Screen (0x1C2) layers via pycgfx."""
    import io
    import struct
    import gltflib

    pycgfx_dir = runtime_base_dir() / "third_party" / "pycgfx"
    if not pycgfx_dir.is_dir() and hasattr(sys, "_MEIPASS"):
        pycgfx_dir = pathlib.Path(sys._MEIPASS) / "third_party" / "pycgfx"  # type: ignore[attr-defined]
    if str(pycgfx_dir) not in sys.path:
        sys.path.insert(0, str(pycgfx_dir))
    import main as pycgfx_main  # type: ignore[import-not-found]

    layers = _extract_title_layers(iso_path, extracted_dir=extracted_dir, force=force)
    chars = layers["chars"]  # type: ignore[index]

    # Authentic BT3 Title Screen layout in 3D depth preserving exact PS2 512x448 -> 400x240 proportions:
    # Camera: pos=(0, 1, 44.786), yfov=30 deg, aspect=5:3.
    sky_vignette = _apply_ellipse_vignette(layers["sky"], rx=0.48, ry=0.46, feather=0.22)
    clouds_vignette = _apply_ellipse_vignette(layers["cloud_front"].resize((256, 64)), rx=0.48, ry=0.46, feather=0.26)

    fg_zoom = 0.80
    scale = 0.84 * fg_zoom
    plane_specs = [
        ("sky_bg", sky_vignette, "BLEND", 0.0, 1.0, -8.5, 45.0, 26.0),
        ("clouds_front", clouds_vignette, "BLEND", 0.0, -4.8, -4.5, 44.0, 11.0),
        _ps2_banner_plane("vegeta",     chars[0],       128, 128, "MASK", -0.60 * fg_zoom,  0.34 * fg_zoom, -1.5, scale),
        _ps2_banner_plane("piccolo",    chars[4],       128, 128, "MASK",  0.54 * fg_zoom,  0.64 * fg_zoom, -1.5, scale),
        _ps2_banner_plane("trunks",     chars[5],       128, 128, "MASK", -0.56 * fg_zoom, -0.22 * fg_zoom,  1.5, scale),
        _ps2_banner_plane("gohan",      chars[1],       128, 256, "MASK", -0.26 * fg_zoom, -0.30 * fg_zoom,  2.8, scale),
        _ps2_banner_plane("goten",      chars[3],       128, 128, "MASK",  0.04 * fg_zoom, -0.34 * fg_zoom,  4.5, scale),
        _ps2_banner_plane("goku",       chars[2],       128, 256, "MASK",  0.48 * fg_zoom, -0.34 * fg_zoom,  6.5, scale),
        _ps2_banner_plane("dragonball", layers["orb"],   64,  64, "MASK",  0.34 * fg_zoom, -0.66 * fg_zoom,  8.5, scale),
        _ps2_banner_plane("bt3_logo",   layers["logo"], 256, 128, "MASK", -0.02 * fg_zoom,  0.30 * fg_zoom, 10.5, scale * 0.94),
    ]

    bin_buf = bytearray()
    buffer_views: list[gltflib.BufferView] = []
    accessors: list[gltflib.Accessor] = []
    images: list[gltflib.Image] = []
    textures: list[gltflib.Texture] = []
    materials: list[gltflib.Material] = []
    primitives: list[gltflib.Primitive] = []

    def _append_bv(raw_bytes: bytes, target: int | None = None) -> int:
        while len(bin_buf) % 4 != 0:
            bin_buf.append(0)
        ofs = len(bin_buf)
        bin_buf.extend(raw_bytes)
        idx = len(buffer_views)
        buffer_views.append(gltflib.BufferView(buffer=0, byteOffset=ofs, byteLength=len(raw_bytes), target=target))
        return idx

    sampler = gltflib.Sampler(magFilter=9729, minFilter=9729, wrapS=33071, wrapT=33071)

    for idx, (name, im, alpha_mode, cx, cy, z, pw, ph) in enumerate(plane_specs):
        # Encode PNG bytes into glTF buffer
        bio = io.BytesIO()
        im.save(bio, format="PNG")
        img_bv = _append_bv(bio.getvalue())
        images.append(gltflib.Image(name=name, bufferView=img_bv, mimeType="image/png"))
        textures.append(gltflib.Texture(sampler=0, source=idx))
        materials.append(
            gltflib.Material(
                name=f"mat_{name}",
                pbrMetallicRoughness=gltflib.PBRMetallicRoughness(
                    baseColorTexture=gltflib.TextureInfo(index=idx),
                    metallicFactor=0.0,
                    roughnessFactor=1.0,
                ),
                alphaMode=alpha_mode,
                alphaCutoff=0.5 if alpha_mode == "MASK" else None,
                doubleSided=False,
            )
        )

        hw, hh = pw * 0.5, ph * 0.5
        verts = [
            (cx - hw, cy - hh, z),
            (cx + hw, cy - hh, z),
            (cx + hw, cy + hh, z),
            (cx - hw, cy + hh, z),
        ]
        norms = [(0.0, 0.0, 1.0)] * 4
        uvs = [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)]
        indices = [0, 1, 2, 0, 2, 3]

        pos_bv = _append_bv(b"".join(struct.pack("<3f", *v) for v in verts), target=34962)
        nrm_bv = _append_bv(b"".join(struct.pack("<3f", *n) for n in norms), target=34962)
        uv_bv = _append_bv(b"".join(struct.pack("<2f", *u) for u in uvs), target=34962)
        idx_bv = _append_bv(struct.pack("<6H", *indices), target=34963)

        pos_acc = len(accessors)
        accessors.append(
            gltflib.Accessor(
                bufferView=pos_bv,
                componentType=5126,
                count=4,
                type="VEC3",
                min=[cx - hw, cy - hh, z],
                max=[cx + hw, cy + hh, z],
            )
        )
        nrm_acc = len(accessors)
        accessors.append(gltflib.Accessor(bufferView=nrm_bv, componentType=5126, count=4, type="VEC3"))
        uv_acc = len(accessors)
        accessors.append(gltflib.Accessor(bufferView=uv_bv, componentType=5126, count=4, type="VEC2"))
        idx_acc = len(accessors)
        accessors.append(gltflib.Accessor(bufferView=idx_bv, componentType=5123, count=6, type="SCALAR"))

        primitives.append(
            gltflib.Primitive(
                attributes=gltflib.Attributes(POSITION=pos_acc, NORMAL=nrm_acc, TEXCOORD_0=uv_acc),
                indices=idx_acc,
                material=idx,
            )
        )

    meshes = [gltflib.Mesh(name="banner_mesh", primitives=primitives)]
    nodes = [gltflib.Node(name="banner", mesh=0)]

    model = gltflib.GLTFModel(
        asset=gltflib.Asset(version="2.0"),
        scenes=[gltflib.Scene(nodes=[0])],
        scene=0,
        nodes=nodes,
        meshes=meshes,
        materials=materials,
        textures=textures,
        images=images,
        samplers=[sampler],
        accessors=accessors,
        bufferViews=buffer_views,
        buffers=[gltflib.Buffer(byteLength=len(bin_buf), uri="banner.bin")],
    )
    gltf = gltflib.GLTF(model=model, resources=[gltflib.FileResource("banner.bin", data=bytes(bin_buf))])

    cgfx_obj = pycgfx_main.convert_gltf(gltf)
    # Match Nintendo/bannertool YAxial billboarding on the single mesh-owning bone so the 3D diorama faces the viewer.
    cmdl = cgfx_obj.data.models["COMMON"]
    cmdl.skeleton.flags = pycgfx_main.SkeletonFlag.IsTranslateAnimationEnabled
    banner_bone = cmdl.skeleton.bones["banner"]
    banner_bone.billboard_mode = pycgfx_main.BillboardMode.YAxial
    banner_bone.flags = (
        pycgfx_main.BoneFlag.IsNeedRendering
        | pycgfx_main.BoneFlag.IsLocalMatrixCalculate
        | pycgfx_main.BoneFlag.IsWorldMatrixCalculate
        | pycgfx_main.BoneFlag.IsRotateZero
        | pycgfx_main.BoneFlag.IsScaleOne
        | pycgfx_main.BoneFlag.IsUniformScale
    )
    # Enforce explicit back-to-front draw priority and per-shape Z centers so BLEND backdrops never draw over MASK layers.
    for idx, (_name, _im, _am, cx, cy, z, _pw, _ph) in enumerate(plane_specs):
        cmdl.meshes.data.contents[idx].priority = idx
        cmdl.shapes.data.contents[idx].oriented_bounding_box.center_pos = pycgfx_main.Vector3(cx, cy, z)
    cgfx_bytes = pycgfx_main.write(cgfx_obj)
    if len(cgfx_bytes) > 512 * 1024:
        raise RuntimeError(f"Generated 3D banner CGFX exceeds 3DS 512 KiB limit ({len(cgfx_bytes)} bytes)")
    out_cgfx.parent.mkdir(parents=True, exist_ok=True)
    out_cgfx.write_bytes(cgfx_bytes)
    return out_cgfx


def compose_bt3_banner_png(
    iso_path: pathlib.Path,
    out_png: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> pathlib.Path:
    """Extract layered Title Screen art from 0x1C2 and composite a 256x128 3DS HOME banner."""
    from PIL import Image, ImageFilter

    with cooker.DiscReader(iso_path=iso_path, extracted_dir=extracted_dir, force=force) as reader:
        arc, _ = reader.read_file_id(TITLE_ARC_FID)
    sec_spans = cooker.parse_pak(arc)
    if not sec_spans:
        raise ValueError("Title Screen archive 0x1C2 has no sections")
    s0_ofs, s0_sz = sec_spans[0]
    raw = cooker.bpe_decode(arc[s0_ofs : s0_ofs + s0_sz])
    res_spans = cooker.parse_pak(raw)
    if len(res_spans) < 10:
        raise ValueError(f"Unexpected Title Screen sub-span count: {len(res_spans)}")

    def _dec(idx: int) -> list[Image.Image]:
        ofs, sz = res_spans[idx]
        return [
            Image.frombytes("RGBA", (t.info.width, t.info.height), t.rgba)
            for t in gs_tex.decode_tex_file(raw[ofs : ofs + sz])
        ]

    # 1. Sky backdrop: warm DBZ sky gradient tinted to match Title clouds
    canvas = Image.new("RGBA", (BANNER_W, BANNER_H), (24, 96, 198, 255))
    sky_px = canvas.load()
    for y in range(BANNER_H):
        t = y / max(1, BANNER_H - 1)
        if t < 0.65:
            u = t / 0.65
            r = int(20 + (98 - 20) * u)
            g = int(94 + (194 - 94) * u)
            b = int(208 + (252 - 208) * u)
        else:
            u = (t - 0.65) / 0.35
            r = int(98 + (248 - 98) * u)
            g = int(194 + (214 - 194) * u)
            b = int(252 + (132 - 252) * u)
        for x in range(BANNER_W):
            sky_px[x, y] = (r, g, b, 255)

    # 2. Cloud layers (res[9] t1 & t2)
    try:
        clouds = _dec(9)
        if len(clouds) >= 3:
            c_back = clouds[1].resize((BANNER_W, 72), Image.Resampling.LANCZOS)
            c_front = clouds[2].resize((BANNER_W, 56), Image.Resampling.LANCZOS)
            canvas.alpha_composite(c_back, (0, 56))
            canvas.alpha_composite(c_front, (0, 74))
    except (ValueError, OSError, KeyError, IndexError) as exc:
        print(f"Warning: skipping banner cloud layer: {exc}")

    # 3. 6 layered fighters (res[1]: 0=Vegeta, 1=Gohan, 2=Goku side, 3=Goku front, 4=Piccolo, 5=Trunks)
    try:
        chars = _dec(1)
        # (tex_idx, target_h, center_x, bottom_y)
        placements = [
            (4, 72, 28, 102),   # Piccolo (far left)
            (5, 82, 228, 124),  # Trunks (far right)
            (0, 92, 62, 122),   # Vegeta (mid left)
            (1, 88, 196, 122),  # Gohan (mid right)
            (2, 92, 128, 96),   # Goku (top center, clear above logo)
        ]
        for idx, th, cx, by in placements:
            if idx >= len(chars):
                continue
            im = chars[idx]
            bbox = im.getbbox()
            if bbox:
                im = im.crop(bbox)
            tw = max(1, int(im.width * (th / max(1, im.height))))
            im = im.resize((tw, th), Image.Resampling.LANCZOS)
            canvas.alpha_composite(im, (cx - tw // 2, by - th))
    except (ValueError, OSError, KeyError, IndexError) as exc:
        print(f"Warning: skipping banner fighter layer: {exc}")

    # 4. Official BT3 logo (res[4] t0) centered in foreground with subtle drop shadow
    try:
        logos = _dec(4)
        if logos:
            logo = logos[0]
            bbox = logo.getbbox()
            if bbox:
                logo = logo.crop(bbox)
            lw = 136
            lh = max(1, int(logo.height * (lw / max(1, logo.width))))
            if lh > 74:
                lh = 74
                lw = max(1, int(logo.width * (lh / max(1, logo.height))))
            logo = logo.resize((lw, lh), Image.Resampling.LANCZOS)
            lx = (BANNER_W - lw) // 2
            ly = BANNER_H - lh - 2
            shadow = Image.new("RGBA", logo.size, (8, 16, 40, 200))
            shadow.putalpha(logo.getchannel("A"))
            shadow = shadow.filter(ImageFilter.GaussianBlur(2))
            canvas.alpha_composite(shadow, (lx + 2, ly + 2))
            canvas.alpha_composite(logo, (lx, ly))
    except (ValueError, OSError, KeyError, IndexError) as exc:
        print(f"Warning: skipping banner logo layer: {exc}")

    out_png.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_png)
    return out_png


def extract_bt3_banner_wav(
    iso_path: pathlib.Path,
    out_wav: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
    max_seconds: float = 3.0,
) -> bool:
    """Decode the English BT3 Title callout ADX (0x8C55) to a <=3 s 22050 Hz mono WAV."""
    try:
        with cooker.DiscReader(iso_path=iso_path, extracted_dir=extracted_dir, force=force) as reader:
            adx_data, _ = reader.read_file_id(TITLE_VOICE_FID)
        samples, channels, rate, _ls, _le, _has_loop = cook_audio.decode_adx(adx_data)
        if not samples or rate <= 0:
            return False
        if rate != 22050:
            samples, _ = cook_audio.resample_pcm16(samples, channels, rate, 22050)
            rate = 22050
        max_frames = int(rate * max_seconds)
        if len(samples) > max_frames * channels:
            samples = samples[: max_frames * channels]
        # 3DS HOME Menu BCWAV banner audio requires 2-channel stereo; duplicate mono samples to L+R.
        if channels == 1:
            stereo: list[int] = []
            for s in samples:
                stereo.append(s)
                stereo.append(s)
            samples = stereo
            channels = 2
        out_wav.parent.mkdir(parents=True, exist_ok=True)
        with wave.open(str(out_wav), "wb") as wf:
            wf.setnchannels(channels)
            wf.setsampwidth(2)
            wf.setframerate(rate)
            wf.writeframes(cook_audio._pcm_to_bytes(samples))
        return True
    except (ValueError, OSError, KeyError, IndexError) as exc:
        print(f"Warning: failed to extract BT3 banner audio: {exc}")
        return False


def build_user_cia(
    iso_path: pathlib.Path,
    out_cia: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> pathlib.Path:
    """Build a personalized 3DS `.cia` using a multi-layer 3D CGFX banner + title audio from the user's ISO."""
    bannertool = find_bundled_tool("bannertool")
    makerom = find_bundled_tool("makerom")
    if not bannertool or not makerom:
        missing = [n for n, p in (("bannertool", bannertool), ("makerom", makerom)) if not p]
        raise RuntimeError(f"Missing required 3DS CIA tools: {', '.join(missing)}")

    repo = runtime_base_dir()
    elf = find_payload_file("3ds-SparkingComet.elf", repo / "build/3ds/3ds-SparkingComet.elf")
    smdh = find_payload_file("3ds-SparkingComet.smdh", repo / "build/3ds/3ds-SparkingComet.smdh")
    rsf = find_payload_file("app.rsf", repo / "meta/app.rsf")
    fallback_wav = find_payload_file("banner.wav", repo / "meta/banner.wav")
    if not elf or not smdh or not rsf:
        raise RuntimeError(
            "Missing prebuilt 3DS payloads (3ds-SparkingComet.elf / .smdh / app.rsf). "
            "Run `make` first or use the packaged Cooker release."
        )

    out_cia.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sc_cia_") as tmp:
        tmp_dir = pathlib.Path(tmp)
        banner_wav = tmp_dir / "banner_bt3.wav"
        if not extract_bt3_banner_wav(iso_path, banner_wav, extracted_dir=extracted_dir, force=force):
            if fallback_wav is None:
                raise RuntimeError("Missing banner.wav fallback")
            banner_wav = fallback_wav
        bnr_path = tmp_dir / "3ds-SparkingComet.bnr"

        proc_env = cooker.clean_subprocess_env()
        proc_kw = cooker.subprocess_hidden_kwargs()
        try:
            cgfx_path = build_bt3_3d_banner_cgfx(iso_path, tmp_dir / "banner_bt3.cgfx", extracted_dir=extracted_dir, force=force)
            subprocess.run(
                [bannertool, "makebanner", "-ci", str(cgfx_path), "-a", str(banner_wav), "-o", str(bnr_path)],
                check=True,
                stdin=subprocess.DEVNULL,
                env=proc_env,
                **proc_kw,
            )
        except Exception as exc:
            print(f"Warning: 3D CGFX banner failed ({exc}); falling back to 2D banner PNG")
            banner_png = compose_bt3_banner_png(iso_path, tmp_dir / "banner_bt3.png", extracted_dir=extracted_dir, force=force)
            subprocess.run(
                [bannertool, "makebanner", "-i", str(banner_png), "-a", str(banner_wav), "-o", str(bnr_path)],
                check=True,
                stdin=subprocess.DEVNULL,
                env=proc_env,
                **proc_kw,
            )
        subprocess.run(
            [
                makerom,
                "-f", "cia",
                "-o", str(out_cia),
                "-elf", str(elf),
                "-rsf", str(rsf),
                "-banner", str(bnr_path),
                "-icon", str(smdh),
                "-desc", "app:4",
                "-exefslogo",
                "-target", "t",
            ],
            check=True,
            stdin=subprocess.DEVNULL,
            env=proc_env,
            **proc_kw,
        )
    return out_cia
