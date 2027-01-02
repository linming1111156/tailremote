import json
import pathlib
import shutil
import subprocess
import sys
import tempfile


def encode(width, height, fps):
    return subprocess.run([sys.argv[1], "0", "/dev/zero", stream, str(width), str(height), str(fps)],
                          stdout=subprocess.PIPE, text=True)


def check(width, height, fps):
    encode(width, height, fps).check_returncode()
    probe = subprocess.check_output(["ffprobe", "-v", "error", "-count_frames", "-show_streams",
                                     "-of", "json", stream])
    meta = json.loads(probe)["streams"][0]
    print(f"{width}x{height}@{fps} -> {meta['width']}x{meta['height']} "
          f"coded={meta['coded_width']}x{meta['coded_height']} level={meta['level']}")
    cap_w, cap_h = (2160, 3840) if height > width else (3840, 2160)
    limit_w = min(max_w or cap_w, cap_w) // align * align
    limit_h = min(max_h or cap_h, cap_h) // align * align
    expected_w = min(width, limit_w, limit_h * width // height) & ~1
    expected_h = min(height, limit_h, limit_w * height // width) & ~1
    coded_w = (expected_w + align - 1) // align * align
    coded_h = (expected_h + align - 1) // align * align
    assert int(meta["nb_read_frames"]) == 6, meta
    assert (meta["width"], meta["height"]) == (expected_w, expected_h)
    assert (meta["coded_width"], meta["coded_height"]) == (coded_w, coded_h)

    luma = coded_w * coded_h
    levels = [(123, 2228224, 133693440), (150, 8912896, 267386880),
              (153, 8912896, 534773760), (156, 8912896, 1069547520)]
    expected_level = next(level for level, size, rate in levels if luma <= size and luma * fps <= rate)
    assert meta["level"] == expected_level, (meta["level"], expected_level)


if not shutil.which("ffprobe"):
    sys.exit(77)
with tempfile.TemporaryDirectory(prefix="tailremote-hevc-") as folder:
    stream = pathlib.Path(folder) / "output.hevc"
    baseline = encode(1280, 720, 60)
    if baseline.returncode == 77:
        sys.exit(77)
    baseline.check_returncode()
    max_w, max_h, min_cb = map(int, baseline.stdout.split())
    align = max(16, min_cb)
    print(f"VA-API limits={max_w}x{max_h} alignment={align}")
    check(1080, 2424, 60)
    check(2424, 1080, 60)
    check(1920, 1080, 60)
    check(3840, 2160, 30)
    check(3840, 2160, 60)
    check(3840, 2160, 120)
    check(4096, 2400, 60)
    check(2400, 4096, 60)
