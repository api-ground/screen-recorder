#!/usr/bin/env python3
"""Cross-checks the ScreenRecorder selftest output with ffprobe.

Usage: verify_mp4.py <selftest_dir> <ffprobe_path>
Exits non-zero when a case fails or ffprobe disagrees with the in-app probe.
"""
import json
import os
import shutil
import subprocess
import sys
from fractions import Fraction


def ffmpeg_binary(ffprobe_path):
    exe = "ffmpeg.exe" if os.name == "nt" else "ffmpeg"
    cand = os.path.join(os.path.dirname(ffprobe_path), exe)
    if os.path.isfile(cand):
        return cand
    found = shutil.which("ffmpeg")
    if found:
        return found
    # CI expands the ffmpeg zip (ffprobe + ffmpeg) into <repo>/ffmpeg.
    roots = [os.getcwd(), os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
    for root in roots:
        base = os.path.join(root, "ffmpeg")
        if not os.path.isdir(base):
            continue
        for dirpath, _dirs, files in os.walk(base):
            if exe in files:
                return os.path.join(dirpath, exe)
    return None


def orientation_means_rgb(ffmpeg_path, mp4, w, h):
    """Decode the first video frame with ffmpeg as rgb24 and return mean RGB of the
    top band (5-20% height) and bottom band (80-95% height), x within 20-80% width."""
    cmd = [
        ffmpeg_path, "-v", "error", "-i", mp4, "-frames:v", "1",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ]
    out = subprocess.run(cmd, capture_output=True, check=False)
    if out.returncode != 0:
        raise RuntimeError(f"ffmpeg frame decode failed for {mp4}: {out.stderr.decode(errors='replace').strip()}")
    frame = out.stdout
    if len(frame) != w * h * 3:
        raise RuntimeError(f"ffmpeg returned {len(frame)} bytes, expected {w * h * 3} ({w}x{h} rgb24)")

    xa, xb = int(w * 0.20), int(w * 0.80)

    def band_mean(y0, y1):
        ya, yb = int(h * y0), int(h * y1)
        sr = sg = sb = 0
        n = 0
        for y in range(ya, yb):
            row = y * w * 3
            for x in range(xa, xb):
                i = row + x * 3
                sr += frame[i]
                sg += frame[i + 1]
                sb += frame[i + 2]
                n += 1
        if n == 0:
            return 0.0, 0.0, 0.0
        return sr / n, sg / n, sb / n

    return band_mean(0.05, 0.20), band_mean(0.80, 0.95)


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

        # Independent orientation cross-check with ffmpeg for the red-top / blue-bottom pattern.
        if info.get("orient") == "red_top_blue_bottom":
            ffmpeg_path = ffmpeg_binary(ffprobe_path)
            if not ffmpeg_path:
                failures.append(f"{name}: ffmpeg not found for orientation cross-check")
            else:
                try:
                    vw, vh = int(v.get("width", 0)), int(v.get("height", 0))
                    top, bottom = orientation_means_rgb(ffmpeg_path, mp4, vw, vh)
                    top_red = top[0] > 150 and top[0] > top[2] + 80 and top[0] > top[1] + 80
                    bottom_blue = bottom[2] > 150 and bottom[2] > bottom[0] + 80 and bottom[2] > bottom[1] + 80
                    print(
                        f"[ffmpeg]    orientation {name}: top RGB=({top[0]:.0f},{top[1]:.0f},{top[2]:.0f}) "
                        f"bottom RGB=({bottom[0]:.0f},{bottom[1]:.0f},{bottom[2]:.0f}) "
                        f"-> {'OK' if (top_red and bottom_blue) else 'WRONG'}"
                    )
                    if not top_red:
                        failures.append(
                            f"{name}: orientation top band is not red: RGB=({top[0]:.0f},{top[1]:.0f},{top[2]:.0f})"
                        )
                    if not bottom_blue:
                        failures.append(
                            f"{name}: orientation bottom band is not blue: RGB=({bottom[0]:.0f},{bottom[1]:.0f},{bottom[2]:.0f})"
                        )
                except Exception as e:  # noqa: BLE001
                    failures.append(f"{name}: ffmpeg orientation check failed: {e}")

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
