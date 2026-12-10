"""Supply and independently measure two synthetic tones on a private PipeWire graph."""
import array
import contextlib
import json
import math
import subprocess
from pathlib import Path

FREQUENCIES = (440, 730)


def amplitudes(data, frequencies):
    samples = array.array('f')
    samples.frombytes(data)
    # 100 ms contains whole periods of both tones. Ignore startup and encoder delay.
    windows = [samples[i:i + 4800] for i in range(4800, len(samples) - 4799, 4800)]
    if not windows:
        raise RuntimeError('Too few decoded samples to measure the two tones')
    def amplitude(hz, window):
        angle = 2 * math.pi * hz / 48000
        real = sum(x * math.cos(angle * i) for i, x in enumerate(window))
        imag = sum(x * math.sin(angle * i) for i, x in enumerate(window))
        return 2 * math.hypot(real, imag) / len(window)
    return tuple(sorted(amplitude(hz, w) for w in windows)[len(windows) // 2] for hz in frequencies)


def check_audio(data, mode):
    system, mic, side_a, side_b = amplitudes(data, (*FREQUENCIES, 400, 770))
    levels = (system, mic)
    expected = {'system': (True, False), 'microphone': (False, True), 'mix': (True, True)}[mode]
    # Voice-priority mixes duck the system tone. Require each expected tone above both an absolute floor
    # and adjacent unexcited frequency bins. Neither fundamental is a harmonic of the other.
    floor = max(8 * max(side_a, side_b), .0025 if mode == 'mix' else .025)
    if not all(level > floor if present else level < .0025 for level, present in zip(levels, expected)):
        raise RuntimeError(f'{mode} audio has 440/730 Hz amplitudes {levels}, adjacent bins {(side_a, side_b)}')
    return tuple(round(x, 4) for x in levels)


@contextlib.contextmanager
def tones(app, home, program, until):
    runtime = Path(app['XDG_RUNTIME_DIR'])
    if runtime != home / 'runtime' or not home.name.startswith('hc-installed-app-') or (runtime / 'pipewire-0').exists():
        raise RuntimeError('Synthetic recording sources require a fresh private session')
    env = dict(app, PULSE_SERVER='unix:' + str(runtime / 'pulse/native'), PIPEWIRE_REMOTE='pipewire-0')
    def pactl(*args):
        return subprocess.check_output(['pactl', *args], env=env, text=True, timeout=5).strip()
    with contextlib.ExitStack() as stack:
        for name in ('pipewire', 'wireplumber', 'pipewire-pulse'):
            stack.enter_context(program([name], env, home / (name + '.log')))
            if name == 'pipewire':
                until(lambda: (runtime / 'pipewire-0').is_socket(), 'private PipeWire socket')
        until(lambda: (runtime / 'pulse/native').is_socket(), 'private Pulse socket')
        for sink in ('hc_system', 'hc_mic_bus'):
            pactl('load-module', 'module-null-sink', 'sink_name=' + sink)
        until(lambda: {'hc_system.monitor', 'hc_mic_bus.monitor'} <=
              {x['name'] for x in json.loads(pactl('-f', 'json', 'list', 'sources'))}, 'synthetic null sinks')
        pactl('load-module', 'module-remap-source', 'master=hc_mic_bus.monitor', 'source_name=hc_microphone')
        pactl('set-default-sink', 'hc_system')
        pactl('set-default-source', 'hc_microphone')
        for hz, sink in zip(FREQUENCIES, ('hc_system', 'hc_mic_bus')):
            stack.enter_context(program(['ffmpeg', '-nostdin', '-v', 'error', '-re', '-f', 'lavfi', '-i',
                                         f'sine=frequency={hz}:sample_rate=48000', '-ac', '2', '-f', 'pulse',
                                         '-device', sink, 'Synthetic tone'], env, home / (sink + '.log')))
        for source, mode in [('hc_system.monitor', 'system'), ('hc_microphone', 'microphone')]:
            raw = subprocess.check_output(['ffmpeg', '-nostdin', '-v', 'error', '-f', 'pulse', '-i', source,
                                           '-t', '0.8', '-ar', '48000', '-ac', '1', '-f', 'f32le', '-'], env=env, timeout=7)
            print(f'Independent {source} calibration at 440/730 Hz {check_audio(raw, mode)}', flush=True)
        yield
