"""tools/make_hdd0_view.py: links or, without the right to make links, copies. Made-up folders; no game files needed."""
import os, subprocess, sys, tempfile

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'make_hdd0_view.py')
NO_LINKS = "import os, runpy, sys\ndef no(*a, **k): raise OSError(1314, 'no right')\nos.symlink = no\nsys.argv = sys.argv[1:]\nrunpy.run_path(sys.argv[0], run_name='__main__')\n"
with tempfile.TemporaryDirectory() as t:
    src = os.path.join(t, 'src'); os.makedirs(os.path.join(src, 'USRDIR', 'DLC'))
    big, small = os.urandom(2 << 20), b'small'
    open(os.path.join(src, 'USRDIR', 'DLC', 'big.ast'), 'wb').write(big)
    open(os.path.join(src, 'PARAM.SFO'), 'wb').write(small)
    for name, start in (('links', [TOOL]), ('no_links', ['-c', NO_LINKS, TOOL])):
        dst = os.path.join(t, name, 'BLUS31159')
        r = subprocess.run([sys.executable, *start, src, dst], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        d = os.path.join(dst, 'USRDIR', 'DLC', 'big.ast')
        assert open(d, 'rb').read() == big and open(os.path.join(dst, 'PARAM.SFO'), 'rb').read() == small
        assert not os.path.exists(dst + '.part')
        assert name == 'links' or not os.path.islink(d)
        open(os.path.join(dst, 'PARAM.SFO'), 'wb').write(b'changed by the game')
        r = subprocess.run([sys.executable, *start, src, dst], capture_output=True, text=True)     # again: keeps local files
        assert r.returncode == 0 and open(os.path.join(dst, 'PARAM.SFO'), 'rb').read() == b'changed by the game', r.stderr
        assert open(os.path.join(src, 'PARAM.SFO'), 'rb').read() == small
    # Stopped in the middle of a file: the piece must not be taken for the file.
    dst = os.path.join(t, 'stopped', 'BLUS31159')
    cut = "import runpy, shutil, sys\ndef half(s, d):\n    open(d, 'wb').write(b'smA'); raise SystemExit(9)\nshutil.copyfile = half\nsys.argv = sys.argv[1:]\nrunpy.run_path(sys.argv[0], run_name='__main__')\n"
    assert subprocess.run([sys.executable, '-c', cut, TOOL, src, dst]).returncode == 9 and not os.path.exists(dst)
    r = subprocess.run([sys.executable, TOOL, '--progress', src, dst], capture_output=True, text=True)
    assert r.returncode == 0 and open(os.path.join(dst, 'PARAM.SFO'), 'rb').read() == small, r.stderr
    assert '@progress 500 -1' in r.stdout and not [f for _, _, fs in os.walk(dst) for f in fs if f.endswith('.copying')]
print('ok')
