from pathlib import Path
import os, psutil, subprocess, tempfile

binary = Path('build-perf/src/qsnote_perf').resolve()
with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
    env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home+'/config', XDG_DATA_HOME=home+'/data',
               XDG_CACHE_HOME=home+'/cache', QT_QPA_PLATFORM="offscreen", QTWEBENGINE_CHROMIUM_FLAGS="--disable-gpu")
    with subprocess.Popen([binary, "tabs", "cpp", "3"], cwd=home, env=env, stdout=subprocess.PIPE, text=True) as proc:
        parent = psutil.Process(proc.pid)
        for line in proc.stdout:
            print(line, end='')
            if line.startswith(('startup ', 'idle ')):
                tree = [parent, *parent.children(recursive=True)]
                values = {p.pid: p.memory_full_info().pss//1024 for p in tree}
                print('psutil', psutil.__version__, 'KiB', values, 'total', sum(values.values()))
        assert proc.wait() == 0
