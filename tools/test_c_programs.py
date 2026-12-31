"""Compile and run the tests written in C: tools/test_*.c, and the toolkit's tests of runs of graphics commands, of the picture options and
of the renderer's helper threads, and of the pages it watches.
Each prints PASS or FAILED."""
import glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MSYS = r'C:\msys64\ucrt64\bin'
cc = os.environ.get('CC') or (os.path.join(MSYS, 'gcc.exe') if os.path.exists(os.path.join(MSYS, 'gcc.exe')) else shutil.which('gcc'))
if not cc: sys.exit('no C compiler found')
env = dict(os.environ, PATH=os.path.dirname(cc) + os.pathsep + os.environ.get('PATH', ''))
bad = []
KIT = os.path.join(os.path.dirname(HERE), 'external', 'ps3recomp')
VIDEO = os.path.join(KIT, 'libs', 'video')
KIT_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_vp_run.c')      # patch 0079 copies such runs in one go
ENHANCE_TEST = os.path.join(VIDEO, 'tests', 'test_enhance.c')     # patches 0083 and 0085
JOBS_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_jobs.c')        # patch 0091
FIFO_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_fifo_fast.c')  # patches 0102 and 0103
RUN_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_vertex_run.c')   # patch 0109
WATCH_TEST = os.path.join(KIT, 'runtime', 'memory', 'tests', 'test_vm_watch.c')   # patch 0110
GPU_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_gpu_fetch.c')    # patch 0117
PIPES_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_pipelines.c')  # patch 0117
REC_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_recorder.c')     # patch 0118
TABLE_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_method_table.c')   # METHOD_TABLE and TEX_SAME_WORD
KIT_ARGS = [os.path.join(VIDEO, 'rsx_commands.c'), '-std=gnu17', '-I', os.path.join(KIT, 'include'), '-I', VIDEO]
with tempfile.TemporaryDirectory() as d:
    for src in sorted(glob.glob(os.path.join(HERE, 'test_*.c'))) + [KIT_TEST, FIFO_TEST, TABLE_TEST, RUN_TEST, GPU_TEST, ENHANCE_TEST, JOBS_TEST] + ([WATCH_TEST, PIPES_TEST, REC_TEST] if os.name == 'nt' else []):
        name = os.path.basename(src); exe = os.path.join(d, name[:-2] + '.exe')
        libs = ['-lsynchronization', '-lwinmm', '-lws2_32'] if os.name == 'nt' else ['-lm']
        r = subprocess.run([cc, '-O2', '-w', '-ffp-contract=off', src] + (KIT_ARGS if src in (KIT_TEST, FIFO_TEST, TABLE_TEST) else [os.path.join(VIDEO, 'rsx_vertex_fetch.c'), '-msse4.1'] + KIT_ARGS[1:] if src == RUN_TEST else
                           [os.path.join(VIDEO, 'rsx_vertex_fetch.c'), os.path.join(VIDEO, 'rsx_vp_decompiler.c'), '-msse4.1'] + KIT_ARGS[1:] if src == GPU_TEST else
                           [os.path.join(VIDEO, 'rsx_d3d12_pipelines.c')] + KIT_ARGS[1:] if src == PIPES_TEST else KIT_ARGS[1:] if src == REC_TEST else []) + ['-o', exe] + libs, capture_output=True, text=True, env=env)
        if r.returncode == 0: r = subprocess.run([exe], capture_output=True, text=True, env=env)
        print(name, 'ok' if r.returncode == 0 else 'FAILED')
        if r.returncode: bad.append(name); print(r.stdout + r.stderr)
sys.exit(len(bad))
