"""Replay a RenderDoc capture and dump it in a form diff_passes.py compares.

    qrenderdoc.exe --python tools/rpcs3ref/extract_rdc.py   (env RDREF_RDC=<capture.rdc>)

Writes next to the capture, in <capture>_x/:
  passes.json   every draw (event id, index/vertex count, instances, colour
                target) grouped into passes: runs of draws to the same colour
                target, as rsxcap groups ours.
  pass_NNN.png  the colour target after the pass's last draw.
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
    for p in passes:
        if not p['rt'] or not p['w']: continue
        ctrl.SetFrameEvent(p['last_eid'], True)
        ts = rd.TextureSave()
        ts.resourceId = rd.ResourceId.Null()
        for rid in tex:
            if int(rid) == p['rt']: ts.resourceId = rid
        ts.destType = rd.FileType.PNG
        ts.mip = 0; ts.slice.sliceIndex = 0
        ts.alpha = rd.AlphaMapping.Discard
        png = os.path.join(OUT, 'pass_%03d.png' % p['idx'])
        ctrl.SaveTexture(ts, png)
        p['png'] = os.path.basename(png)
    json.dump({'rdc': RDC, 'draws': recs, 'passes': passes}, open(os.path.join(OUT, 'passes.json'), 'w'), indent=1)
    LOG.write('draws %d passes %d\n' % (len(recs), len(passes)))
    ctrl.Shutdown(); cap.Shutdown()

try:
    main()
except Exception:
    LOG.write(traceback.format_exc())
LOG.close()
os._exit(0)
