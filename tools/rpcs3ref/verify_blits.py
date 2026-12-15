"""Run under qrenderdoc --python with RDREF_RDC and RDREF_OUT set."""
import json
import os
import traceback
from pathlib import Path
import renderdoc as rd


def actions(nodes):
    for node in nodes:
        yield node
        yield from actions(node.children)


def analyze(ctrl, out):
    tex = {t.resourceId: t for t in ctrl.GetTextures()}
    events = list(actions(ctrl.GetRootActions()))
    copies = {}
    for a in events:
        if a.flags & rd.ActionFlags.Copy and a.copySource in tex and a.copyDestination in tex:
            pair = a.copySource, a.copyDestination
            if all((tex[r].width, tex[r].height) == (1280, 720) for r in pair):
                copies.setdefault(pair, []).append(a.eventId)
    report = []

    def read(rid, eid, name):
        ctrl.SetFrameEvent(eid, True)
        data = bytes(ctrl.GetTextureData(rid, rd.Subresource(0, 0, 0)))
        if not os.environ.get('RDREF_SUMMARY_ONLY'):
            (out / (name + '.bin')).write_bytes(data)
        return data

    for (src, dst), ids in copies.items():
        report.append(dict(src=int(src), dst=int(dst), events=ids, fmt=tex[src].format.Name()))
        if len(ids) != 2:
            continue

        prefix = str(ids[0]) + '_'
        prior = max((a.eventId for a in events if a.eventId < ids[0] and a.flags & rd.ActionFlags.Drawcall), default=0)
        source = read(src, prior, prefix+'source')
        before = read(dst, prior, prefix+'before')
        first = read(dst, ids[0], prefix+'first')
        second = read(dst, ids[1], prefix+'second')
        if len(source) != 1280*720*4:
            continue
        expected = b''.join(source[i:i+4096]+before[i+4096:i+5120]
                            for i in range(0, len(source), 5120))
        report[-1].update(first_exact=first == expected, second_exact=second == source,
                          changed_bytes=sum(a != b for a,b in zip(source,before)))
        for a in events:
            if a.eventId <= ids[1] or not a.flags & rd.ActionFlags.Drawcall:
                continue
            ctrl.SetFrameEvent(a.eventId, True)
            views = ctrl.GetPipelineState().GetReadOnlyResources(rd.ShaderStage.Pixel, False)
            if any(v.descriptor.resource == dst for v in views):
                sampled = read(dst, a.eventId, prefix+'sampled')
                report[-1].update(reader=a.eventId, observed=sampled == source)
                break
    (out/'copies.json').write_text(json.dumps(report, indent=2))


out = Path(os.environ['RDREF_OUT'])
out.mkdir(parents=True, exist_ok=True)
try:
    cap = rd.OpenCaptureFile()
    assert cap.OpenFile(os.environ['RDREF_RDC'], '', None) == rd.ResultCode.Succeeded
    status, ctrl = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError(str(status))
    analyze(ctrl, out)
    ctrl.Shutdown()
    cap.Shutdown()
except Exception:
    (out/'error.txt').write_text(traceback.format_exc())
    os._exit(1)
os._exit(0)
