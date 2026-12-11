# Run inside qrenderdoc:  qrenderdoc.exe --python tools/rd_frame_summary.py
# Compact per-draw summary of a capture: colour targets (by debug name), index
# count, and the post-VS clip positions of the first 3 vertices (w sign shows
# geometry behind the camera / collapsed). Saves every colour target that any
# draw wrote, after the last draw, as PNG in RD_PNG_DIR (local, game imagery:
# never commit). RD_CAPTURE, RD_OUT, RD_PNG_DIR, RD_MAX (draws listed).
import os, struct, traceback
import renderdoc as rd

CAPTURE = os.environ["RD_CAPTURE"]
OUT = os.environ.get("RD_OUT", CAPTURE + ".summary.txt")
PNG = os.environ.get("RD_PNG_DIR", "")
MAXD = int(os.environ.get("RD_MAX", "100000"))
log = open(OUT, "w")
def p(*a):
    log.write(" ".join(str(x) for x in a) + "\n"); log.flush()

try:
    cap = rd.OpenCaptureFile()
    p("open:", cap.OpenFile(CAPTURE, "", None))
    res = cap.OpenCapture(rd.ReplayOptions(), None)
    ctl = res[1] if isinstance(res, tuple) else res
    names = {r.resourceId: r.name for r in ctl.GetResources()}
    draws = []
    def walk(acts):
        for a in acts:
            if a.flags & (rd.ActionFlags.Drawcall | rd.ActionFlags.Clear):
                draws.append(a)
            walk(a.children)
    walk(ctl.GetRootActions())
    p("actions:", len(draws))
    rts = {}
    for i, a in enumerate(draws):
        ctl.SetFrameEvent(a.eventId, True)
        st = ctl.GetPipelineState()
        outs = [o.resource for o in st.GetOutputTargets() if o.resource != rd.ResourceId.Null()]
        for o in outs: rts[o] = a.eventId
        if i >= MAXD: continue
        tgt = ",".join(names.get(o, str(o)) for o in outs)
        if a.flags & rd.ActionFlags.Clear:
            p("%4d eid=%d CLEAR %s" % (i, a.eventId, tgt)); continue
        pos = ""
        try:
            mf = ctl.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
            n = min(a.numIndices, 3)
            if mf.vertexResourceId != rd.ResourceId.Null() and n:
                d = ctl.GetBufferData(mf.vertexResourceId, mf.vertexByteOffset, mf.vertexByteStride * n)
                pos = " ".join("(%.2f %.2f %.2f %.2f)" % struct.unpack_from("<4f", d, v * mf.vertexByteStride) for v in range(n))
        except Exception as e:
            pos = "vsout err %s" % e
        ps = st.GetShader(rd.ShaderStage.Pixel)
        p("%4d eid=%d n=%d rt=[%s] ps=%s %s" % (i, a.eventId, a.numIndices, tgt, names.get(ps, ps), pos))
    if PNG and draws:
        ctl.SetFrameEvent(draws[-1].eventId, True)
        os.makedirs(PNG, exist_ok=True)
        for rid, eid in rts.items():
            s = rd.TextureSave(); s.resourceId = rid; s.destType = rd.FileType.PNG
            s.alpha = rd.AlphaMapping.Discard
            fn = os.path.join(PNG, "%s.png" % (names.get(rid, str(rid)).replace(" ", "_").replace("/", "_")[:60]))
            p("save", fn, ctl.SaveTexture(s, fn))
    ctl.Shutdown(); cap.Shutdown()
    p("done")
except Exception:
    p(traceback.format_exc())
log.close()
import sys; sys.exit(0)
