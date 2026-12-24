"""Tests for profile joins, timeline boundaries, and exhibition progress."""
import io
import runpy
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
atlas = runpy.run_path(str(HERE/'profile_atlas.py'))
mapping = runpy.run_path(str(HERE/'function_map.py'))
report = runpy.run_path(str(HERE/'exhibition_report.py'))


class ProfileTest(unittest.TestCase):
    def test_trace_boundaries(self):
        source = """# ps3_ftrace start_us=100 end_us=300 spans=5 dropped=2
T 3 worker one
5 0 420 0 80 120
6 0 420 0 120 140
2 3 a 5c5e24 130 155
2 3 2 5c5e24 290 330
2 3 1 5c5e24 20 50
"""
        header,names,kinds,totals = atlas['parse_spans'](io.StringIO(source))
        self.assertEqual(header['dropped'],'2')
        self.assertEqual(names[3],'worker one')
        self.assertEqual(totals[5,0,0x420,0],[1,20,20,0])
        self.assertEqual(totals[6,0,0x420,0],[1,20,20,0])
        self.assertEqual(totals[2,3,0,0x5c5e24],[2,35,25,12])
        self.assertEqual(kinds[2],3)
        with self.assertRaises(ValueError):
            atlas['parse_spans'](io.StringIO(source.replace('spans=5','spans=6')))

    def test_spu_facts(self):
        code = b"""loc_00000300:
        spu_wrch(ctx, MFC_Cmd, ctx->gpr[2]);
        if (x) goto loc_00000300;
        goto loc_00000308;
loc_00000308:
        ctx->gpr[2] = spu_rdch(ctx, MFC_RdAtomicStat);
"""
        facts=mapping['spu_facts'](code)
        self.assertEqual(facts['local_backedge'],1)
        self.assertEqual(facts['wrch:MFC_Cmd'],1)
        self.assertEqual(facts['rdch:MFC_RdAtomicStat'],1)

    def test_anchor_and_buffered_tail(self):
        with tempfile.TemporaryDirectory() as folder:
            prefix=Path(folder)/'run'
            prefix.with_suffix('.csv').write_text('t,flips,draws,hold,vtx\n0,10,100,0,1\n25,11,500,2,5\n70,12,900,1,8\n80,1')
            prefix.with_suffix('.out').write_text('[cellPad] PAD_SCRIPT t=+600.0s press 0x4000\n')
            err=prefix.with_suffix('.err')
            err.write_text('[PRESENTS] render_frames=14 presented=13 last_draws=5\nFIFO resync (jump-park)\n')
            data=report['summarize'](prefix,10)
            self.assertEqual(data['last_complete_flip'],12)
            self.assertEqual(data['logged_presented'],13)
            self.assertEqual(data['status'],'invalid: relative presses without a draw anchor')
            self.assertEqual(data['resyncs'],['jump-park'])
            self.assertEqual(data['unobserved_seconds'],9.93)
            err.write_text('[RSXCAP] KEY_AFTER: frame with 1300 draws at 12; captures follow')
            data=report['summarize'](prefix)
            self.assertEqual(data['relative_presses'],[600])
            self.assertEqual(data['status'],'relative sequence incomplete')
            self.assertEqual(data['bands']['pre-anchor']['fps'],40)
            self.assertEqual(data['bands']['early']['p95_ms'],45)


if __name__=='__main__':
    unittest.main()
