"""Integration checks against the local v1.02 index. Run after function_map.py build."""
import sqlite3
import runpy
import tempfile
import unittest
from pathlib import Path

atlas = runpy.run_path(str(Path(__file__).with_name('function_map.py')))


class TraceTest(unittest.TestCase):
    def test_address_pair_and_store(self):
        def scan(*words):
            return list(atlas['materialized_addresses'](((w,) for w in words),0x1000))
        self.assertEqual(scan(0x3CE0018C,0x38800000,0x30E7EF30,0x90E60000),[
            (0x1000,0x1008,0x18BEF30,None,None,None),
            (0x1000,0x1008,0x18BEF30,0x100C,6,0)])
        self.assertEqual(scan(0x3CE0018C,0x60E8EF30)[0][2],0x18CEF30)
        for barrier in (0x4E800020,0x48000005,0x38E00000,0x80E60000):
            self.assertEqual(scan(0x3CE0018C,barrier,0x30E7EF30),[])
        self.assertEqual(len(scan(0x3CE0018C,0x30E7EF30,0x38E00000,0x90E60000)),1)

    def test_leaf_contract(self):
        leaf = atlas['leaf_contract']
        self.assertEqual(leaf(0x3860FFFF,0x4E800020),'ReturnConstant_-1')
        self.assertEqual(leaf(0x8063FFF0,0x4E800020),'ReadU32_R3-0x10')
        self.assertIsNone(leaf(0x8063FFF0,0x60000000))
        self.assertIsNone(leaf(0x80640010,0x4E800020))

    def test_indirect_trace(self):
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        db.executescript("""
            create table fn(module,addr,symbol);
            create table label(module,addr,name);
            create table guest_call(pc,kind);
            create table opd(descriptor,addr,toc);
            create table slot(location,descriptor);
            insert into guest_call values(16,'bcctrl'),(32,'bcctrl');
            insert into opd values(1,64,80),(2,68,80);
            insert into slot values(268,1),(276,2),(524,1);
        """)
        with tempfile.TemporaryDirectory() as folder:
            trace = Path(folder)/'requests.csv'
            trace.write_text('tid,lr,target,toc,explicit_target\n'
                             '1,00000014,00000040,00000050,0\n'
                             '1,00000024,00000044,00000050,0\n'
                             '1,00000014,00000040,00000050,1\n'
                             '1,00000024,00000044,00000051,0\n')
            for _ in range(2):
                atlas['import_trace'](db,trace)
            self.assertEqual(db.execute('select count(*),sum(linked),sum(descriptor_match) from dispatch_map').fetchone(),(4,3,3))
            self.assertEqual(atlas['table_candidates'](db,'10+C,20+14'),{256:[64,68]})
            trace.write_text('tid,lr,target,toc,explicit_target\n1,00000014,0')
            with self.assertRaises(ValueError):
                atlas['import_trace'](db,trace)


class NamingRuleTest(unittest.TestCase):
    """Rules run on hand-made machine code, so they need no local index."""
    def setUp(self):
        import sys
        sys.path.insert(0,str(Path(__file__).resolve().parent))
        import name_functions
        self.nf = name_functions

    def image(self,code,texts=()):
        import struct
        nf = self.nf
        class Fake(nf.Image):
            def __init__(self): pass
            def word(self,addr): return code[addr//4] if 0<=addr//4<len(code) else None
            def text(self,addr): return dict(texts).get(addr)
        return Fake()

    def test_returned_text_needs_whole_body(self):
        texts = {0x18CEF30:'Drive'}
        load = [0x3C60018D,0x3063EF30]               # lis r3; addic r3 (signed low half)
        self.assertEqual(self.nf.returned_text(self.image(load+[0x4E800020],texts),0),'Drive')
        self.assertIsNone(self.nf.returned_text(self.image(load+[0x80630000,0x4E800020],texts),0))
        self.assertIsNone(self.nf.returned_text(self.image(load+[0x60000000]*4,texts),0))

    def test_constants_drop_overwritten_registers(self):
        last = None
        for _,_,regs in self.nf.constants([0x3CE0018C,0x30E7EF30,0x80E60000,0x4E800020]):
            last = dict(regs)
        self.assertEqual(last,{})                    # lwz r7 replaced the address

    def test_short_bodies(self):
        blr = 0x4E800020
        nf = self.nf
        self.assertEqual(nf.abi_helper(self.image([0xFBC1FFF0,0xFBE1FFF8,0xF8010010,blr]),0),'Abi.SaveGpr_30_31_via_r1')
        self.assertIsNone(nf.abi_helper(self.image([0xFBC1FFF0,0xF8010010,blr]),0))   # r31 missing
        self.assertEqual(nf.global_leaf(self.image([0x3C6001CA,0x80636694,blr]),0),'Global.ReadU32_01CA6694')
        self.assertIsNone(nf.global_leaf(self.image([0x3C6001CA,0x80646694,blr]),0))  # unrelated base
        self.assertEqual(nf.syscall_wrapper(self.image([0x44000002,blr]),0,{0:'SYS_X'}),('SYS_X',0))
        self.assertIsNone(nf.syscall_wrapper(self.image([0x44000002,0x44000002,blr]),0,{0:'SYS_X'}))

    def test_class_and_command_names(self):
        name = self.nf.class_name
        self.assertEqual(name([(0x18,'News'),(0x1C,'Blaze::Mut::News')])[0],'Blaze::Mut::News')
        self.assertEqual(name([(0x18,'FMShrine')])[0],'FMShrine')
        for text in ('ps3','OSDK_NO_FRIENDS','Stat Rules','PROMO'):
            self.assertIsNone(name([(0x18,text)]),text)
        self.assertEqual(self.nf.command_name([(4,'goto'),(8,'goto [name] - jump')]),'goto')
        self.assertIsNone(self.nf.command_name([(4,'goto'),(8,'gotoxy [a] - other')]))


class CodeFactsTest(unittest.TestCase):
    """The whole-function reader and its naming rules, on hand-made input."""
    def setUp(self):
        import sys
        sys.path.insert(0,str(Path(__file__).resolve().parent))
        import code_facts
        self.cf = code_facts

    def test_constants_survive_calls_only_in_saved_registers(self):
        code = [0x3FE0018D,0x3BFFEF30,0x3C80018D,0x48000101,0x60000000,0x4E800020]   # r31 = 018CEF30, r4 = 018D0000, bl
        facts = self.cf.flow(lambda pc: code[pc//4] if 0<=pc//4<len(code) else None,0,4*len(code))
        self.assertEqual((facts[12].get(31),facts[12].get(4)),(0x18CEF30,0x18D0000))
        self.assertEqual((facts[16].get(31),facts[16].get(4)),(0x18CEF30,None))

    def test_paths_that_disagree_give_no_constant(self):
        code = [0x38800001,0x41820008,0x38800002,0x60000000,0x4E800020]              # li r4,1; beq +8; li r4,2
        facts = self.cf.flow(lambda pc: code[pc//4] if 0<=pc//4<len(code) else None,0,4*len(code))
        self.assertEqual(facts[8].get(4),1)
        self.assertIsNone(facts[12].get(4))

    def test_method_names_in_text(self):
        self.assertEqual(self.cf.method_in('GameSetup::Start - begin'),'GameSetup::Start')
        self.assertIsNone(self.cf.method_in('Imex::SharedPtr-Fixed'))                # a type, used as an allocation tag
        self.assertIsNone(self.cf.method_in('GameSetup::mList: x'))

    def test_text_can_follow_binary_data(self):
        elf = b'\0\0\0\0'+b'Abcdefg\0'+b'\xc5\x48\xf8\xf8'+b'Text\0'
        start = self.cf.CODE_START
        self.assertEqual([self.cf.starts_text(elf,start+n) for n in (4,8,16)],[True,False,True])

    def test_only_state_handlers_have_an_owner(self):
        self.assertEqual(self.cf.owner_of('PlayState.Juke.Enter'),'PlayState.Juke')
        self.assertIsNone(self.cf.owner_of('PlayState.SharedBy3.Exit_00B00000'))
        self.assertIsNone(self.cf.owner_of('PlayState.Checks_Punt_00D90038'))

    def families(self,methods):
        """Five tables of four slots. Slots 0 and 4 are shared, slots 8 and C are each class's own."""
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        db.executescript("""create table slot(location,run_start,descriptor); create table opd(descriptor,addr);
            create table class_table(base,name); create table entry_kind(addr,kind);""")
        for i in range(5):
            base = 0x1800000+i*0x100
            db.execute('insert into class_table values(?,?)',(base,f'Class{i}'))
            for n,addr in enumerate((0x20000,0x20100,0x30000+i*0x100,0x40000+i*0x100)):
                db.execute('insert into slot values(?,?,?)',(base+4*n,base,addr))
                db.execute('insert or ignore into opd values(?,?)',(addr,addr))
        db.executescript("delete from opd where rowid not in (select min(rowid) from opd group by descriptor); insert into entry_kind select addr,'descriptor' from opd")
        return {a: n for a,n,_,_ in self.cf.role_claims(db,methods)}

    def test_slot_names_need_three_siblings_that_agree(self):
        known = {0x30000+i*0x100: f'Class{i}::Start' for i in range(3)}
        self.assertEqual(self.families(known),{0x30300:'Class3::Start',0x30400:'Class4::Start'})
        self.assertEqual(self.families({**known,0x30300:'Class3::Stop'}),{})
        known.pop(0x30200)
        self.assertEqual(self.families(known),{})


class FunctionMapTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        path = Path(__file__).resolve().parents[1] / 'build/functions.sqlite'
        if not path.exists():
            raise unittest.SkipTest('Build the local function map first')
        cls.db = sqlite3.connect(path.as_uri()+'?mode=ro', uri=True)

    @classmethod
    def tearDownClass(cls):
        cls.db.close()

    def test_entry(self):
        self.assertEqual(self.db.execute('select addr,toc from opd where descriptor=0x1bd0e48').fetchone(),
                         (0x10250,0x1c75050))

    def test_guarded_calls(self):
        self.assertEqual(self.db.execute("""
            select pc from guest_call where kind='bcctrl' and pc in
            (0x6fe854,0x6fe960,0x6fe9c4) order by pc""").fetchall(),
            [(0x6fe854,),(0x6fe960,),(0x6fe9c4,)])

    def test_render_table_stores(self):
        self.assertEqual(self.db.execute("""
            select near_entry,value,store_pc,base_reg from xref
            where disp=0 and store_pc in (0x6f518c,0x6fb2f4) order by store_pc
            """).fetchall(),[(0x6f5164,0x18bef30,0x6f518c,6),
                             (0x6fb2dc,0x18bf0c8,0x6fb2f4,7)])

    def test_diagnostics_remain_distinct_from_reviewed_names(self):
        self.assertEqual(self.db.execute("""
            select distinct method,confidence from method_hint join label on near_entry=addr
            where module='ppu' and addr=0xf332e4
            """).fetchall(),[('DevicePlatC::BlockGpuOnTransfer','observed')])
        self.assertIsNone(self.db.execute("""
            select near_entry from method_hint join label on near_entry=addr
            where module='ppu' and confidence='string_hint'
            group by near_entry having count(distinct method)>1
            """).fetchone())
        self.assertEqual(self.db.execute('select owner from table_hint where base=0x1918010').fetchone(),
                         ('CareerStatbookConcrete',))

    def test_references(self):
        for sql in [
            "select 1 from opd where addr not in (select addr from fn where module='ppu')",
            "select 1 from edge left join fn on fn.module=edge.module and fn.addr=edge.dst where symbol is null",
            "select 1 from label left join fn using(module,addr) where symbol is null",
            "select 1 from firmware left join fn on fn.addr=firmware.addr and fn.nid=firmware.nid and module='ppu' where symbol is null",
            "select 1 from job left join spu_role on job.module=spu_role.module and entry=addr and role='registered' where addr is null",
        ]:
            self.assertIsNone(self.db.execute(sql).fetchone(),sql)

    def test_script_names_agree_with_data_tables(self):
        """The bridge call and the {function, name} table are separate evidence for one name."""
        import name_functions as nf
        elf = (Path(__file__).resolve().parents[1]/'inputs/EBOOT.ELF').read_bytes()
        image = nf.Image(elf)
        opd = dict(self.db.execute('select descriptor,addr from opd'))
        stubs = dict(self.db.execute("select addr,name from claim where rule='script_stub'"))
        checked = 0
        for addr in range(0x1CB6800,0x1CBAE4C,4):
            if image.word(addr) in opd:
                name = image.text(image.word(addr+4))
                self.assertEqual(stubs[opd[image.word(addr)]].split('::')[1],name+'.ScriptStub')
                checked += 1
        self.assertEqual(checked,2205)

    def test_diagnostics_agree_with_class_tables(self):
        rows = self.db.execute("""select a.name,b.name from claim a join claim b using(addr)
            where a.rule='string_hint' and b.rule='class_slot'""").fetchall()
        self.assertGreater(len(rows),100)
        for hint,slot in rows:
            self.assertEqual(hint.split('::')[-2],slot.split('.')[0].split('@')[0].split('::')[-1])

    def test_player_states(self):
        """The number comes from the code that builds the states, the name from each state's own GetName."""
        self.assertEqual(self.db.execute('select count(*),count(distinct number) from play_state').fetchone(),(116,103))
        states = dict(self.db.execute('select number,name from play_state where number is not null'))
        self.assertEqual([states[n] for n in (0x0F,0x13,0x1D,0x40,0x4D)],['RunBlock','ManCoverage','Punt','Pass','StiffArm'])
        self.assertIsNone(self.db.execute('select 1 from fn_state where number not in (select number from play_state where number is not null)').fetchone())
        self.assertEqual(self.db.execute("""select confidence from label join opd using(addr) join slot using(descriptor) join play_state on base=run_start
            where module='ppu' and play_state.name='StiffArm' and location=base+8""").fetchone(),('state_slot',))

    def test_data_is_not_named_as_code(self):
        self.assertIsNone(self.db.execute("""select 1 from label join entry_kind using(addr)
            where module='ppu' and kind='data'""").fetchone())
        self.assertEqual(self.db.execute("select count(*) from entry_kind where kind='data'").fetchone(),(21709,))
        self.assertIsNone(self.db.execute("select 1 from opd where addr>=0x16D9F00").fetchone())

    def test_frame_end(self):
        rows = self.db.execute("select dst from edge where module='ppu' and src=0xf241c8 and kind='call'")
        self.assertEqual({r[0] for r in rows},{0x122ef04,0x16d8a38,0xf24028})

    def test_linked_calls_match_executable(self):
        self.assertIsNone(self.db.execute("""
            select 1 from lifted_call l left join guest_call g using(pc)
            where g.pc is null or g.kind='other' or g.dst is not l.dst limit 1""").fetchone())
        self.assertEqual(self.db.execute("""
            select (select count(dst) from lifted_call) =
                   (select sum(sites) from edge where module='ppu' and kind='call')
            """).fetchone(),(1,))

    def test_shared_vblank_registration(self):
        self.assertEqual(self.db.execute("""
            select count(distinct pc),count(*) from lifted_call where dst=0x16d8a00
            """).fetchone(),(6,7))
        self.assertEqual(self.db.execute("""
            select src from lifted_call where pc=0xf32034 order by src
            """).fetchall(),[(0xf317fc,),(0xf31808,)])
        self.assertEqual(self.db.execute("""
            select addr,toc from opd where descriptor=0x1c415d8
            """).fetchone(),(0xf3361c,0x1c75050))
        self.assertEqual(self.db.execute("""
            select kind,dst from guest_call where pc=0xf3357c
            """).fetchone(),('bcctrl',None))

    def test_overlay_isolation(self):
        count = self.db.execute('select count(distinct module) from spu_role where addr=0xb0').fetchone()[0]
        self.assertGreater(count,1)
        self.assertEqual(self.db.execute("select role from spu_role where module='_spu_pic' and addr=0x18178").fetchone(),
                         ('dispatch_stub',))


if __name__ == '__main__':
    unittest.main()
