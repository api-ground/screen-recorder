#!/usr/bin/env python3
"""Cross-checks the ScreenRecorder selftest output with ffprobe.

Usage: verify_mp4.py <selftest_dir> <ffprobe_path>
Exits non-zero when a case fails or ffprobe disagrees with the in-app probe.
"""
import json
import os
import subprocess
import sys
from fractions import Fraction


def ffprobe(ffprobe_path, mp4):
    cmd = [
        ffprobe_path, "-v", "error", "-print_format", "json",
        "-show_streams", "-show_format", mp4,
    ]
    out = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if out.returncode != 0:
        raise RuntimeError(f"ffprobe failed for {mp4}: {out.stderr.strip()}")
    return json.loads(out.stdout)


def main():
    if len(sys.argv) < 3:
        print("usage: verify_mp4.py <selftest_dir> <ffprobe>")
        return 2
    selftest_dir = sys.argv[1]
    ffprobe_path = sys.argv[2]

    with open(os.path.join(selftest_dir, "selftest.json"), "r", encoding="utf-8") as f:
        data = json.load(f)

    failures = []
    total = len(data["cases"])
    for case in data["cases"]:
        name = case["name"]
        if not case.get("ok"):
            failures.append(f"{name}: in-app selftest case marked failed")
        mp4 = os.path.join(selftest_dir, case["file"])
        if not os.path.isfile(mp4):
            failures.append(f"{name}: missing file {mp4}")
            continue
        try:
            probe = ffprobe(ffprobe_path, mp4)
        except Exception as e:  # noqa: BLE001
            failures.append(f"{name}: {e}")
            continue
        streams = probe.get("streams", [])
        fmt = probe.get("format", {})
        videos = [s for s in streams if s.get("codec_type") == "video"]
        audios = [s for s in streams if s.get("codec_type") == "audio"]
        info = case.get("info", {})

        if not videos:
            failures.append(f"{name}: ffprobe found no video stream")
            continue
        v = videos[0]
        if v.get("codec_name") != "h264":
            failures.append(f"{name}: video codec is {v.get('codec_name')}, expected h264")
        vdur = float(v.get("duration") or fmt.get("duration") or 0)
        r_fps = v.get("r_frame_rate", "0/1")
        avg_fps = v.get("avg_frame_rate", "0/1")
        try:
            r_fps_val = Fraction(r_fps)
        except ZeroDivisionError:
            r_fps_val = Fraction(0)
        expected_fps = None
        if info.get("fps"):
            expected_fps = int(info["fps"])
        elif name == "screen_full_60_audio":
            expected_fps = 60
        elif name == "screen_region_pause_60":
            expected_fps = 60
        elif name == "screen_window_60":
            expected_fps = 60
        if expected_fps is not None and abs(float(r_fps_val) - expected_fps) > 0.05:
            failures.append(f"{name}: ffprobe r_frame_rate={r_fps} (avg {avg_fps}), expected ~{expected_fps}")

        dur_ms_expected = int(info.get("durationMs", 0))
        if dur_ms_expected and abs(vdur * 1000 - dur_ms_expected) > 200:
            failures.append(f"{name}: ffprobe video duration {vdur*1000:.0f}ms differs from in-app {dur_ms_expected}ms")

        want_audio = info.get("audioTrack") == "true"
        if want_audio:
            if not audios:
                failures.append(f"{name}: expected an audio stream but ffprobe found none")
            else:
                a = audios[0]
                if a.get("codec_name") != "aac":
                    failures.append(f"{name}: audio codec is {a.get('codec_name')}, expected aac")
                if int(a.get("channels", 0)) != 2:
                    failures.append(f"{name}: audio channels {a.get('channels')}, expected 2")
                adur = float(a.get("duration") or 0)
                if adur and abs(adur - vdur) > 0.12:
                    failures.append(f"{name}: A/V length mismatch video={vdur:.3f}s audio={adur:.3f}s")
                print(f"[ffprobe]   audio duration {adur:.3f}s (video {vdur:.3f}s, delta {abs(adur-vdur)*1000:.0f}ms)")

        print(
            f"[ffprobe] {name}: {v.get('codec_name')} {v.get('width')}x{v.get('height')} "
            f"profile={v.get('profile')} level={v.get('level')} r_fps={r_fps} avg_fps={avg_fps} "
            f"nb_frames={v.get('nb_frames')} dur={vdur:.3f}s size={os.path.getsize(mp4)}b "
            f"audio={[(a.get('codec_name'), a.get('sample_rate'), a.get('channels')) for a in audios]}"
        )

    print(f"verification: {total - len({f.split(':')[0] for f in failures})}/{total} cases clean")
    if failures:
        print("FAILURES:")
        for f in failures:
            print("  -", f)
        return 1
    print("ALL CASES VERIFIED WITH FFPROBE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
