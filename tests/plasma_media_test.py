"""Decode media written by the Plasma worker into a private, caller-owned staging FD."""
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

fixture = Path(sys.argv[1]).resolve()
if not all(shutil.which(binary) for binary in ('ffmpeg', 'ffprobe')):
    sys.exit(77)


def probe(path, *args):
    return json.loads(subprocess.check_output(['ffprobe', '-v', 'error', *args, '-of', 'json', path], timeout=10))


def decoded(path, size=(65, 49)):
    if path.suffix == '.webp':
        # Qt also decodes animated WebP on distributions whose FFmpeg decoder supports only stills.
        frames = subprocess.check_output([fixture, '--decode-webp', path], text=True, timeout=10).splitlines()
        pts, elapsed, pixels = [], 0, []
        for row in frames:
            w, h, delay, r, g, b = map(int, row.split())
            assert (w, h) == (65, 49) and delay > 0
            pts.append(elapsed / 1000)
            elapsed += delay
            pixels.append((r, g, b))
        return pts, elapsed / 1000, pixels
    doc = probe(path, '-show_streams', '-show_frames', '-show_entries',
                'stream=width,height,codec_type:frame=best_effort_timestamp_time,duration_time')
    [stream] = doc['streams']
    assert (stream['codec_type'], stream['width'], stream['height']) == ('video', *size), stream
    frames = doc['frames']
    pts = [float(f['best_effort_timestamp_time']) for f in frames]
    raw = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', path, '-fps_mode', 'passthrough',
                                   '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-'], timeout=10)
    stride = size[0] * size[1] * 3
    assert len(raw) == len(pts) * stride
    return pts, pts[-1] + float(frames[-1]['duration_time']), [raw[i:i + stride] for i in range(0, len(raw), stride)]


def check_colors(samples, expected, tolerance=40):
    assert len(samples) == len(expected), (len(samples), len(expected))
    for rgb, color in zip(samples, expected):
        assert max(abs(a - b) for a, b in zip(rgb[:3], color)) < tolerance, (rgb[:3], color)


with tempfile.TemporaryDirectory(prefix='ps-media-test-') as temp:
    root = Path(temp)
    work = root / 'private'
    work.mkdir(mode=0o700)
    env = dict(os.environ, TMPDIR=str(work))
    colors = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)]

    def record(fmt, scenario, codec=None, alpha=False, check=True):
        path = root / f'{scenario}-{codec or "default"}{"-alpha" if alpha else ""}.{fmt}'
        extra = {'PS_RECORD_CODEC': codec} if codec else {}
        subprocess.run([fixture, fmt, path, scenario, 'off'], check=check, timeout=20, stderr=subprocess.DEVNULL if not check else None,
                       env=dict(env, **extra, **({'PS_RECORD_ALPHA': '1'} if alpha else {})))
        assert not list(work.iterdir()), 'Private encoder intermediates survived worker destruction'
        assert path.stat().st_mode & 0o077 == 0
        return path

    for fmt in ('mp4', 'mov', 'mkv', 'webm', 'gif', 'apng', 'webp'):
        for scenario in ('sparse', 'early', 'still'):
            path = record(fmt, scenario)
            pts, end, samples = decoded(path)
            changes = {'sparse': [0, .1, .35, .75], 'early': [0, .1], 'still': [0]}[scenario]
            duration = 1.5 if scenario == 'sparse' else .425
            tolerance = .021 if fmt == 'gif' else .003
            assert len(pts) == len(changes) + 1, (fmt, scenario, pts)
            assert all(abs(t - expected) < tolerance for t, expected in zip(pts, changes)), (fmt, scenario, pts)
            assert pts[-1] > pts[-2] and abs(end - duration) < tolerance, (fmt, scenario, pts, end)
            check_colors(samples, colors[:len(changes)] + [colors[len(changes) - 1]])
        print(f'{fmt}: sparse timestamps, early stop, one-frame hold and native 65x49 pixels passed', flush=True)

    def codec_name(path):
        return probe(path, '-show_entries', 'stream=codec_name')['streams'][0]['codec_name']

    def software_x264(path):
        return b'x264 - core' in path.read_bytes()

    def sparse_ok(path, size=(65, 49), tolerance=40):
        pts, end, samples = decoded(path, size)
        assert len(pts) == 5 and all(abs(t - e) < .003 for t, e in zip(pts, [0, .1, .35, .75])), (path.name, pts)
        assert abs(end - 1.5) < .003, (path.name, end)
        check_colors([s[:3] for s in samples], colors + [colors[-1]], tolerance)

    paths = {}
    # PS_EXPECT_HARDWARE=1 marks a host run where NVENC or VA-API must work.
    expect_hardware = os.environ.get('PS_EXPECT_HARDWARE') == '1'
    def hardware_h264(size):
        source = ['-f', 'lavfi', '-i', f'color=s={size[0]}x{size[1]}:r=1,format=rgba', '-frames:v', '1']
        attempts = [source + ['-pix_fmt', 'yuv420p', '-c:v', 'h264_nvenc']]
        attempts += [['-vaapi_device', d] + source + ['-vf', 'format=nv12,hwupload', '-c:v', 'h264_vaapi']
                     for d in sorted(glob.glob('/dev/dri/renderD*'))]
        return any(subprocess.run(['ffmpeg', '-nostdin', '-loglevel', 'quiet', *a, '-f', 'null', '-'],
                                  stdin=subprocess.DEVNULL, timeout=20).returncode == 0 for a in attempts)

    # Where no hardware H.264 encoder accepts odd frames, automatic selection keeps the exact-size 4:4:4 software encoder.
    odd = record('mp4', 'sparse', 'auto')
    sparse_ok(odd)
    if not hardware_h264((65, 49)) and not software_x264(odd):
        raise AssertionError('Odd-size automatic MP4 did not fall back to libx264')
    # Even frames let each family use an available hardware encoder; the tight tolerance catches a wrong YUV matrix.
    # The legacy libx265 name stays odd to cover its 4:4:4 software path.
    for fmt, codec, expected in (('mp4', 'h264', 'h264'), ('mp4', 'h265', 'hevc'), ('mov', 'h265', 'hevc'),
                                 ('mp4', 'av1', 'av1'), ('mkv', 'ffv1', 'ffv1'), ('mkv', 'vp9', 'vp9'),
                                 ('mkv', 'h265', 'hevc'), ('webm', 'av1', 'av1'), ('webm', 'auto', 'vp9'),
                                 ('mp4', 'ffv1', 'h264'), ('webm', 'h264', 'vp9'), ('mp4', 'libx265', 'hevc')):
        scenario, size = ('sparse', (65, 49)) if codec == 'libx265' else ('even', (320, 240))
        path = paths[fmt, codec] = record(fmt, scenario, codec)
        assert codec_name(path) == expected, (fmt, codec, codec_name(path))
        sparse_ok(path, size, 12)
        print(f'{fmt}/{codec}: {expected} stream, timestamps and native pixels passed', flush=True)
    for fmt in ('mp4', 'mov'):
        tag = probe(paths[fmt, 'h265'], '-show_entries', 'stream=codec_tag_string')['streams'][0]['codec_tag_string']
        assert tag == 'hvc1', (fmt, tag)
    even = record('mp4', 'even', 'auto')
    sparse_ok(even, (320, 240), 12)
    hardware = not software_x264(even)
    if expect_hardware and not hardware:
        raise AssertionError('Automatic MP4 did not select the available hardware encoder')
    print(f'Even-size automatic MP4 used {"a hardware" if hardware else "the libx264 software"} encoder', flush=True)

    def alpha_columns(path):
        if path.suffix == '.webp':
            rows = subprocess.check_output([fixture, '--decode-webp-alpha', path], text=True, timeout=10).splitlines()
            return [[tuple(map(int, row.split()[i:i + 4])) for i in (0, 4, 8)] for row in rows]
        decoder = ['-c:v', 'libvpx-vp9'] if path.suffix == '.webm' else []  # FFmpeg's native VP9 decoder drops alpha.
        raw = subprocess.check_output(['ffmpeg', '-v', 'error', *decoder, '-i', path, '-fps_mode', 'passthrough',
                                       '-pix_fmt', 'rgba', '-f', 'rawvideo', '-'], timeout=20)
        stride = 65 * 49 * 4
        return [[tuple(raw[i + (24 * 65 + x) * 4:i + (24 * 65 + x) * 4 + 4]) for x in (10, 45, 61)] for i in range(0, len(raw), stride)]

    # Straight alpha survives in every alpha-capable container: opaque, half and clear columns in every frame.
    for fmt, codec in (('webm', None), ('mkv', None), ('mkv', 'ffv1'), ('webm', 'vp9'), ('apng', None), ('webp', None)):
        path = record(fmt, 'alpha', codec, alpha=True)
        expected = {'webm': 'vp9', 'mkv': 'ffv1'}.get(fmt)
        assert not expected or codec_name(path) == expected, (fmt, codec, codec_name(path))
        frames = alpha_columns(path)
        assert len(frames) == 5, (fmt, len(frames))
        for (opaque, half, clear), color in zip(frames, colors + [colors[-1]]):
            assert opaque[3] == 255 and max(abs(a - b) for a, b in zip(opaque, color)) < 12, (fmt, opaque, color)
            assert abs(half[3] - 128) <= 8 and max(abs(a - b) for a, b in zip(half, color)) < 24, (fmt, half, color)
            assert clear[3] <= 8, (fmt, clear)
        print(f'{fmt}/{codec or "auto"}: straight alpha kept in every frame', flush=True)
    # Formats and codecs without alpha refuse a transparent recording instead of flattening it.
    for fmt, codec in (('mp4', None), ('mov', None), ('gif', None), ('mkv', 'h264'), ('webm', 'av1')):
        assert record(fmt, 'alpha', codec, alpha=True, check=False).stat().st_size == 0, (fmt, codec)
    print('MP4, MOV, GIF, MKV/H.264 and WebM/AV1 refused transparent recording', flush=True)

    hdr = record('mp4', 'hdr')
    pts, end, frames = decoded(hdr)
    for frame in frames:
        # Linear scRGB patches at 20, 80 and 320 nits, on a 203-nit reference-white output.
        for x, expected in ((8, 88), (32, 169), (55, 255)):
            rgb = frame[3 * x:3 * x + 3]
            assert all(abs(channel - expected) <= 4 for channel in rgb), (x, expected, rgb)
    tags = probe(hdr, '-show_entries', 'stream=color_space,color_transfer,color_primaries,color_range')['streams'][0]
    assert tags == {'color_range': 'tv', 'color_space': 'bt709', 'color_transfer': 'iec61966-2-1', 'color_primaries': 'bt709'}, tags
    for scenario in ('cancel', 'resize'):
        assert record('mp4', scenario).stat().st_size == 0
    for action in ('--sound-capture', '--sound-finalize', '--sound-list'):
        assert subprocess.run([fixture, '--media-audio', action], stdin=subprocess.DEVNULL, timeout=2, check=False).returncode == 2
    print('HDR sample conversion, SDR tags, source change, interrupted finalization and private cleanup passed')
