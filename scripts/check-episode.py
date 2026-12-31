#!/usr/bin/env python3
"""Check a TailRemote episode without modifying its files or printing input values."""
import argparse
import json
import math
import shutil
import subprocess
import sys
from collections import Counter
from pathlib import Path


def records(path):
    with path.open(encoding="utf-8-sig") as stream:
        for number, line in enumerate(stream, 1):
            if not line.strip():
                continue
            try:
                item = json.loads(line)
            except ValueError as exc:
                raise ValueError(f"{path.name}:{number}: invalid JSON") from exc
            if not isinstance(item, dict):
                raise ValueError(f"{path.name}:{number}: expected an object")
            if item.get("type") != "schema":
                yield number, item


def check(directory, decode):
    manifest = json.loads((directory / "episode.json").read_text(encoding="utf-8-sig"))
    video = manifest["video"]
    duration = int(manifest["duration_ns"])
    errors, warnings = [], []
    if manifest.get("recorder_valid") is False:
        errors.append("Recorder reported an invalid episode")
    video_path = directory / "video.annexb"
    video_size = video_path.stat().st_size
    count = keys = offset = changes = nonkey_changes = 0
    last_time = last_key = None
    last_format = None
    max_gap = 0
    for line, frame in records(directory / "frames.jsonl"):
        t, start, size = int(frame["t_ns"]), int(frame["offset"]), int(frame["bytes"])
        if start != offset or size <= 0:
            errors.append(f"frames.jsonl:{line}: invalid byte range")
            break
        if t < 0 or (last_time is not None and t < last_time):
            errors.append(f"frames.jsonl:{line}: timestamp moved backwards")
            break
        if t > duration + 100_000_000:
            errors.append(f"frames.jsonl:{line}: timestamp exceeds episode duration")
            break
        if not count and not frame.get("key"):
            errors.append("First video frame is not marked as a keyframe")
        if frame.get("key"):
            keys += 1
            last_key = t
        fmt = tuple(frame.get(k, video.get(k)) for k in ("width", "height", "fps"))
        if any(not isinstance(v, (int, float)) or v <= 0 for v in fmt):
            errors.append(f"frames.jsonl:{line}: invalid video format")
            break
        if last_format is not None and fmt != last_format:
            changes += 1
            if not frame.get("key"):
                nonkey_changes += 1
        if last_time is not None:
            max_gap = max(max_gap, t - last_time)
        count += 1
        offset += size
        last_time, last_format = t, fmt
    if not count or not keys:
        errors.append("No decodable starting keyframe in the frame index")
    if offset != video_size:
        errors.append(f"Frame index covers {offset} bytes, video contains {video_size}")
    if last_time is not None and duration - last_time > 5_000_000_000:
        warnings.append("Video ended more than 5 seconds before the episode ended")
    if max_gap > 5_000_000_000:
        warnings.append("A video frame gap exceeded 5 seconds")
    if nonkey_changes:
        warnings.append(f"{nonkey_changes} format changes did not start on a keyframe")

    event_counts = Counter()
    held_keys, held_buttons = set(), set()
    duplicates = unmatched = 0
    last_event = -1
    for line, event in records(directory / "events.jsonl"):
        t = int(event["t_ns"])
        if t < last_event or t < 0 or t > duration + 100_000_000:
            errors.append(f"events.jsonl:{line}: invalid timestamp")
            break
        last_event = t
        kind = event.get("type", "unknown")
        event_counts[kind] += 1
        if kind == "key" or kind == "pointer_button":
            held = held_keys if kind == "key" else held_buttons
            identity = event.get("code") if kind == "key" else event.get("button")
            if event.get("action") == "down":
                if identity in held and not event.get("repeat"):
                    duplicates += 1
                held.add(identity)
            elif event.get("action") == "up":
                if identity not in held:
                    unmatched += 1
                held.discard(identity)
        for key in ("x", "y", "dx", "dy"):
            if key in event and (not isinstance(event[key], (int, float)) or not math.isfinite(event[key])):
                errors.append(f"events.jsonl:{line}: invalid coordinate or wheel value")
                break
    if duplicates or unmatched or held_keys or held_buttons:
        warnings.append(f"Input transitions: {duplicates} duplicate downs, {unmatched} unmatched ups, "
                        f"{len(held_keys) + len(held_buttons)} held at end")
    if not event_counts:
        warnings.append("No input events; confirm whether the task involved input")

    cursor_count = 0
    cursor_file = directory / "cursor-samples.jsonl"
    if cursor_file.exists():
        last_cursor = -1
        for line, sample in records(cursor_file):
            t = int(sample["t_ns"])
            if t < last_cursor or t < 0 or t > duration + 100_000_000:
                errors.append(f"cursor-samples.jsonl:{line}: invalid timestamp")
                break
            last_cursor = t
            cursor_count += 1
    else:
        warnings.append("No system cursor sample file")
    diagnostics = directory / "recording-diagnostics.jsonl"
    if diagnostics.exists():
        for line, entry in records(diagnostics):
            if entry.get("level") == "error":
                errors.append(f"recording-diagnostics.jsonl:{line}: {entry.get('event', 'error')}")

    decode_ok = None
    if decode:
        decode_ok = False
        ffmpeg = shutil.which("ffmpeg")
        if not ffmpeg:
            errors.append("ffmpeg is required for --decode")
        else:
            codec = {"H264": "h264", "H265": "hevc"}.get(str(video.get("codec", "")).upper())
            if not codec:
                errors.append("Unknown video codec")
            else:
                result = subprocess.run([ffmpeg, "-v", "error", "-xerror", "-f", codec, "-i",
                                         str(video_path), "-map", "0:v:0", "-f", "null", "-"],
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
                if result.returncode:
                    errors.append("Video decode failed: " + result.stderr.strip()[:500])
                else:
                    decode_ok = True
    return {"frames": count, "keyframes": keys, "video_bytes": video_size,
            "format_changes": changes, "max_frame_gap_ms": round(max_gap / 1e6, 2),
            "events": dict(event_counts), "cursor_samples": cursor_count,
            "decoded": decode_ok, "errors": errors, "warnings": warnings}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("episode", type=Path)
    parser.add_argument("--decode", action="store_true", help="also decode video with ffmpeg")
    args = parser.parse_args()
    try:
        result = check(args.episode, args.decode)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        print(f"Episode check failed: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return int(bool(result["errors"]))


if __name__ == "__main__":
    sys.exit(main())
