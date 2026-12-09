"""Makes the 40 synthetic test clips the tests use (1080p30 H.264 + AAC sine tone, 3-8 s each).

Usage: python make_test_clips.py <path to ffmpeg.exe> <output folder, normally <data>/testmedia/clips>
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ff, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)


def make(i):
    n = 3 + i % 6
    src = "testsrc2" if i % 2 else "smptehdbars"
    cmd = [ff, "-y", "-v", "error",
           "-f", "lavfi", "-i", f"{src}=size=1920x1080:rate=30:duration={n}",
           "-f", "lavfi", "-i", f"sine=frequency={200 + i * 20}:duration={n}",
           "-vf", f"hue=h={(i * 37) % 360}", "-c:v", "libopenh264", "-b:v", "8M", "-g", "60",
           "-c:a", "aac", "-shortest", os.path.join(out, f"clip{i:02d}.mp4")]
    return subprocess.run(cmd, capture_output=True, text=True).returncode


with ThreadPoolExecutor(4) as ex:
    failed = sum(1 for rc in ex.map(make, range(1, 41)) if rc)
print(f"made {40 - failed} of 40 clips in {out}")
sys.exit(1 if failed else 0)
