"""tools/perf_report.py reads a log and names what limits the frame rate. No game files needed."""
import importlib.util, os

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('perf_report', os.path.join(HERE, 'perf_report.py'))
p = importlib.util.module_from_spec(spec); spec.loader.exec_module(p)

ROW = ('{kind} at={at} scene={scene} frames=600 fps={fps} low1=20.0 p50=33.25 p95=40.00 p99=50.00 worst=90 over25=600 over38=30 over50=5 over100=0 '
       'draws=1500 render={render} gpuwait=1.00 present=0.50 hold=2.00 gpu={gpu} shaders=3 shader_ms=1\r\n')
LOG = ('NCAA Football 14 recompilation, performance log 1\r\nbuild: PerfTest-Dev, 69 toolkit patches\r\n'
       'cpu: Example CPU 6-Core, 6 cores, 12 threads, usable 12, avx2 yes\r\nmemory: 16000 MB, 9000 MB free at the start\r\n'
       'gpu: Built-in Graphics, 128 MB, driver 1.2.3.4, vendor 1002 device 0001\r\n'
       'gpu in use: Example Card, 8000 MB, driver 1.2.3.4, vendor 10DE device 0002\r\ngame files on: SSD, shader cache on: SSD\r\n\r\n'
       + ROW.format(kind='frames', at=10, scene='play', fps=30, render=28, gpu=5)
       + 'slow at=9.5 scene=play ms=90 render=20.0 gpuwait=1.0 hold=0.0 shaders=2 shader_ms=0.5 disk_ms=41.5 draws=1500\r\n'
       + 'system at=10 cores_busy=5.5 memory_free=8000 sound_gaps=7 sound_dry=0 cpu_mhz=4000 cpu_limit=4500 cpu_base=4500 disk_reads=812 disk_mb=36.2 disk_ms=1573 disk_worst=62.6\r\n'
       + 'threads at=60 count=90 "RSX vblank"=95% "spu 0:1"=40%\r\n')

log = p.parse(LOG)
assert p.gpu_name(log) == 'Example Card'
assert log['about']['cpu'].startswith('Example CPU')
assert log['total']['play']['fps'] == 30                       # no total line yet: the last interval stands in
assert log['threads'][0]['RSX vblank'] == 95
assert log['system'][0]['sound_gaps'] == 7
assert log['system'][0]['disk_ms'] == 1573 and log['slow'][0]['disk_ms'] == 41.5
total = p.parse(LOG + ROW.format(kind='total', at=60, scene='play', fps=45, render=5, gpu=16)
                + ROW.format(kind='total', at=60, scene='cutscene', fps=29.9, render=5, gpu=4)
                + 'event freeze after 12.0 minutes\r\n')
assert total['total']['play']['fps'] == 45 and total['events'] == ['freeze after 12.0 minutes']
assert p.limit(log['total']['play'], 60).startswith('graphics thread')
assert p.limit(total['total']['play'], 60) == 'graphics card'
assert p.limit(total['total']['cutscene'], 30) == 'reaches its rate'
assert p.limit(p.parse(ROW.format(kind='total', at=60, scene='play', fps=40, render=6, gpu=4))['total']['play'], 60).startswith('game threads')
# A clock line has a value per second. Seconds without a match on screen (2 ms or less) and clocks seen under three times are left out.
CLOCK = ('clock at=10 core=600,600,600,1900,1900,1900,300,300,1200,0 memory=100,100,100,1750,1750,1750,100,100,900,0 '
         'gpu=24.0,26.0,25.0,7.0,7.5,8.0,0.5,0.4,12.0,9.0 gpuwait=17.0,18.0,19.0,0.0,0.0,0.1,0.0,0.0,2.0,1.0 frames=22,22,22,24,24,24,60,60,24,24\r\n')
timed = p.parse(LOG + CLOCK)
assert timed['gpus'] == log['gpus']                             # not taken for a graphics card
assert p.clocks(timed) == [(3, 100, 25.0, 18.0), (3, 1750, 7.5, 0.0)]
assert p.clocks(log) == []
p.show('example', timed, True)
old = p.parse(LOG.replace(' disk_ms=41.5', '').replace(' disk_reads=812 disk_mb=36.2 disk_ms=1573 disk_worst=62.6', ''))      # a log of an older release
p.show('older', old, True)
p.show('example', total, True)
print('ok')
