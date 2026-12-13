"""Replay a RenderDoc capture and dump it in a form diff_passes.py compares.

    qrenderdoc.exe --python tools/rpcs3ref/extract_rdc.py   (env RDREF_RDC=<capture.rdc>)

Writes next to the capture, in <capture>_x/:
  passes.json   every draw (event id, index/vertex count, instances, colour
                target) grouped into passes: runs of draws to the same colour
                target, as rsxcap groups ours.
  pass_NNN.png  the colour target after the pass's last draw.
  pass_NNN/dDDDD.png  with RDREF_DRAWS=<pass>[,<pass>...]: the colour target
                after each draw of those passes.
  RDREF_RAW=1 also saves native mip-zero colour and depth bytes at each
  attachment run's last draw. raw.json records formats and event IDs.
"""
import json, os, traceback
import renderdoc as rd

RDC = os.environ['RDREF_RDC']
OUT = os.path.splitext(RDC)[0] + '_x'
os.makedirs(OUT, exist_ok=True)
LOG = open(os.path.join(OUT, 'extract_log.txt'), 'w')

def flatten(actions, out):
    for a in actions:
        if a.flags & rd.ActionFlags.Drawcall:
            out.append(a)
        if a.children:
            flatten(a.children, out)
    return out

def main():
    cap = rd.OpenCaptureFile()
    st = cap.OpenFile(RDC, '', None)
    if st != rd.ResultCode.Succeeded:
        LOG.write('open failed %s\n' % st); return
    st, ctrl = cap.OpenCapture(rd.ReplayOptions(), None)
    if st != rd.ResultCode.Succeeded:
        LOG.write('replay failed %s\n' % st); return
    tex = {t.resourceId: t for t in ctrl.GetTextures()}
    draws = flatten(ctrl.GetRootActions(), [])
    passes, cur = [], None
    recs = []
    for a in draws:
        rt = a.outputs[0]
        key = int(rt)
        if cur is None or cur['rt'] != key:
            t = tex.get(rt)
            cur = {'idx': len(passes), 'rt': key, 'w': t.width if t else 0, 'h': t.height if t else 0,
                   'fmt': t.format.Name() if t else '', 'draws': [], 'last_eid': 0}
            passes.append(cur)
        cur['draws'].append(len(recs)); cur['last_eid'] = a.eventId
        recs.append({'eid': a.eventId, 'n': a.numIndices, 'inst': a.numInstances, 'rt': key,
                     'pass': cur['idx'], 'name': a.GetName(cap.GetStructuredData()) if hasattr(a, 'GetName') else ''})
    if os.environ.get('RDREF_RAW') == '1':
        raw = []
        for i, a in enumerate(draws):
            if i + 1 < len(draws):
                nxt = draws[i + 1]
                if (a.outputs[0], a.depthOut) == (nxt.outputs[0], nxt.depthOut):
                    continue
            ctrl.SetFrameEvent(a.eventId, True)
            for role, rid in [('colour', a.outputs[0]), ('depth', a.depthOut)]:
                t = tex.get(rid)
                if not t:
                    continue
                name = 'eid_%d_%s.bin' % (a.eventId, role)
                data = ctrl.GetTextureData(rid, rd.Subresource(0, 0, 0))
                with open(os.path.join(OUT, name), 'wb') as f:
                    f.write(data)
                raw.append(dict(file=name, eid=a.eventId, role=role, resource=int(rid),
                                w=t.width, h=t.height, fmt=t.format.Name(), size=len(data),
                                pass_index=recs[i]['pass']))
        with open(os.path.join(OUT, 'raw.json'), 'w') as f:
            json.dump(raw, f, indent=1)
    def save(rt, eid, png):
        ctrl.SetFrameEvent(eid, True)
        ts = rd.TextureSave()
        ts.resourceId = rd.ResourceId.Null()
        for rid in tex:
            if int(rid) == rt: ts.resourceId = rid
        ts.destType = rd.FileType.PNG
        ts.mip = 0; ts.slice.sliceIndex = 0
        ts.alpha = rd.AlphaMapping.Discard
        ctrl.SaveTexture(ts, png)
    want = {int(x) for x in os.environ.get('RDREF_DRAWS', '').split(',') if x.strip()}
    for p in passes:
        if not p['rt'] or not p['w']: continue
        png = os.path.join(OUT, 'pass_%03d.png' % p['idx'])
        save(p['rt'], p['last_eid'], png)
        p['png'] = os.path.basename(png)
        if p['idx'] in want:
            d = os.path.join(OUT, 'pass_%03d' % p['idx']); os.makedirs(d, exist_ok=True)
            for k, ri in enumerate(p['draws']):
                save(p['rt'], recs[ri]['eid'], os.path.join(d, 'd%04d.png' % k))
    json.dump({'rdc': RDC, 'draws': recs, 'passes': passes}, open(os.path.join(OUT, 'passes.json'), 'w'), indent=1)
    LOG.write('draws %d passes %d\n' % (len(recs), len(passes)))
    ctrl.Shutdown(); cap.Shutdown()

try:
    main()
except Exception:
    LOG.write(traceback.format_exc())
LOG.close()
os._exit(0)
