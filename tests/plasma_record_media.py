"""Inspect independent decoded media, frame times, bar positions and selected audio."""
import json
import math
import runpy
import subprocess
from itertools import pairwise
from pathlib import Path


def decode(path, *args):
    return subprocess.check_output(['ffmpeg', '-nostdin', '-v', 'error', '-i', path, *args, '-'], timeout=15)


def probe(path, *args):
    return json.loads(subprocess.check_output(['ffprobe', '-v', 'error', *args, '-of', 'json', path], timeout=8))


def phase(row):
    # Average four adjacent samples to tolerate GIF palette dithering inside each flat band.
    colors = [tuple(sum(row[3 * ((x + dx) % 128) + channel] for dx in range(4)) / 4
                    for channel in range(3)) for x in range(128)]
    green = {i for i, (r, g, b) in enumerate(colors) if g > 170 and r < 80 and b < 120}
    blue = [i for i, (r, g, b) in enumerate(colors) if r < 80 and g < 95 and b > max(70, r + 30, g + 15)]
    if not (20 <= len(green) <= 28 and 98 <= len(blue) <= 108):
        raise RuntimeError(f'Motion strip has {len(green)} green and {len(blue)} blue pixels across one 128-pixel period')
    return next(i for i in sorted(green) if (i - 1) % 128 not in green)


def inspect(path, size, seconds, audio, source):
    if path.stat().st_mode & 0o077:
        raise RuntimeError(f'Recording has unexpected permissions {oct(path.stat().st_mode & 0o777)}')
    if path.suffix == '.webp':
        lines = subprocess.check_output([source, '--inspect-webp', path], text=True, timeout=8).splitlines()
        pts, phases, duration = [], set(), 0.0
        for line in lines:
            width, height, delay, pixels = line.split()
            if (int(width), int(height)) != size:
                raise RuntimeError(f'Animated WebP decoded to {width}×{height}, expected {size}')
            pts.append(duration)
            duration += int(delay) / 1000
            phases.add(phase(bytes.fromhex(pixels)))
    else:
        streams = probe(path, '-show_streams')['streams']
        [video] = [s for s in streams if s['codec_type'] == 'video']
        if (video['width'], video['height']) != size:
            raise RuntimeError(f'Expected native media dimensions {size}, got {video["width"]}×{video["height"]}')
        expected_codec = {'.gif': 'gif', '.apng': 'apng'}.get(path.suffix)
        if expected_codec and video['codec_name'] != expected_codec:
            raise RuntimeError(f'Expected {expected_codec}, decoded {video["codec_name"]}')
        frames = probe(path, '-select_streams', 'v:0', '-show_frames', '-show_entries',
                       'frame=best_effort_timestamp_time,duration_time')['frames']
        pts = [float(f['best_effort_timestamp_time']) for f in frames]
        if not pts:
            raise RuntimeError('No decoded video frames')
        duration = pts[-1] + float(frames[-1].get('duration_time', 0))
        strips = decode(path, '-map', '0:v:0', '-vf', 'crop=128:1:64:96:exact=1', '-fps_mode', 'passthrough',
                        '-pix_fmt', 'rgb24', '-f', 'rawvideo')
        stride = 128 * 3
        if len(strips) != len(pts) * stride:
            raise RuntimeError('Decoded frames and presentation timestamps differ in count')
        phases = {phase(strips[i:i + stride]) for i in range(0, len(strips), stride)}
        sound = [s for s in streams if s['codec_type'] == 'audio']
        if len(sound) != int(audio != 'off'):
            raise RuntimeError(f'{audio} recording contains {len(sound)} audio streams')
        if sound:
            raw = decode(path, '-map', '0:a:0', '-ar', '48000', '-ac', '1', '-f', 'f32le')
            levels = runpy.run_path(str(Path(__file__).with_name('plasma_record_audio.py')))['check_audio'](raw, audio)
            audio_duration = len(raw) / (48000 * 4)
            if abs(audio_duration - duration) > .4:
                raise RuntimeError(f'Decoded audio spans {audio_duration:.3f}s, video spans {duration:.3f}s')
            print(f'{audio} recording measured independent 440/730 Hz amplitudes {levels}', flush=True)
    tolerance = .04 if path.suffix in ('.gif', '.apng', '.webp') else .45
    if (len(pts) < 4 or len(phases) < 3 or not all(math.isfinite(t) for t in pts) or abs(pts[0]) > .2 or
            any(not 0 < b - a <= .65 for a, b in pairwise(pts)) or abs(duration - seconds) > tolerance):
        raise RuntimeError(f'{path.suffix} expected {seconds:.2f}s of moving frames; decoded {duration:.3f}s, '
                           f'{len(phases)} phases, PTS {pts}')
    print(f'Decoded {path.suffix} {size[0]}×{size[1]}, {len(pts)} frames spanning {duration:.3f}s '
          f'with {len(phases)} distinct bar positions', flush=True)
