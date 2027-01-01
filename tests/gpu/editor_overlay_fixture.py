# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared deterministic title and artwork inputs for editor GPU tests."""
import hashlib
import json
from pathlib import Path
import shutil


def q(num, den=1):
    return {"num": num, "den": den}


def titles(root, size=9):
    font = root / "overlay-font.ttf"
    if not font.exists():
        shutil.copyfile(Path(__file__).parents[1] / "editor/fonts/DejaVuSans.ttf", font)
    style = dict(font=dict(path=font.name, sha256=hashlib.sha256(font.read_bytes()).hexdigest()),
                 size=size, wrap_width=32, align="left", padding=1,
                 foreground="#ffffffff", outline=dict(width=0, color="#00000000"),
                 safe=dict(left=0, right=0, top=0, bottom=0))
    return [
        dict(style, id="first-title", text="Ab", begin=q(0), end=q(4, 25), background="#103a50c0",
             transform=dict(x=6, y=8, scale=q(1), rotation=0)),
        dict(style, id="second-title", text="Fg", begin=q(1, 25), end=q(4, 25), background="#a530207f",
             transform=dict(x=10, y=10, scale=q(1), rotation=0)),
    ]


def overlays(root, doc, video_asset, video_clip):
    doc["canvas"] = {"width": 64, "height": 48}
    doc["titles"] = titles(root)
    doc["layout_scene"] = "overlay-scene.json"
    scene = {"width": 64, "height": 48,
             "root": {"id": "artwork", "background": "#361866a0", "children": [
                 {"id": "stage", "width": 54, "height": 36,
                  "overlay": {"anchor": "center", "z": 1}},
                 {"id": "captions", "width": 60, "height": 22,
                  "overlay": {"anchor": "bottom-left", "z": 2}},
             ]}}
    (root / doc["layout_scene"]).write_text(json.dumps(scene))
    next(clip for clip in doc["clips"] if clip["id"] == video_clip)["transform"]["box"] = "stage"
    srt = root / "overlay-captions.srt"
    srt.write_bytes(b"1\n00:00:00,040 --> 00:00:00,120\nOne\n\n"
                    b"2\n00:00:00,120 --> 00:00:00,200\nTwo\n")
    doc["subtitle_attachments"] = [dict(id="captions-source", asset=video_asset, stream=0, path=srt.name,
        sha256=hashlib.sha256(srt.read_bytes()).hexdigest(), source_time_base=q(1, 1000))]
    doc["subtitle_style"] = dict(visible=True, box="captions", role="caption")
    style = {k: v for k, v in doc["titles"][0].items() if k not in ("id", "text", "begin", "end")}
    style.update(anchor="top-center", align="center", background="#10201880",
                 transform=dict(x=0, y=0, scale=q(1), rotation=0))
    doc["design"] = {"roles": {"caption": style}}
    return doc
