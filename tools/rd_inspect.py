# Run inside qrenderdoc:  qrenderdoc.exe --python rd_inspect.py
# Replays CAPTURE, and for every draw prints the post-VS SV_Position of the first
# vertices, the VS input attribute 0, and vertex cbuffer b0 constants c466/c467.
import os, struct, traceback
import renderdoc as rd

CAPTURE = os.environ.get("RD_CAPTURE", os.path.join(os.path.dirname(__file__), "..", "build") + r"\rdoc\gcm_capture_2.rdc")
OUT = os.environ.get("RD_OUT", os.path.join(os.path.dirname(__file__), "..", "build") + r"\rdoc\inspect.txt")
log = open(OUT, "w")
def p(*a):
    log.write(" ".join(str(x) for x in a) + "\n"); log.flush()

def floats(b, off, n):
    return struct.unpack_from("<%df" % n, b, off)

try:
    cap = rd.OpenCaptureFile()
    r = cap.OpenFile(CAPTURE, "", None)
    p("open:", r)
    res = cap.OpenCapture(rd.ReplayOptions(), None)
    controller = res[1] if isinstance(res, tuple) else res
    p("replay:", res[0] if isinstance(res, tuple) else "ok")

    def walk(acts, out):
        for a in acts:
            if a.flags & rd.ActionFlags.Drawcall:
                out.append(a)
            walk(a.children, out)
    draws = []
    walk(controller.GetRootActions(), draws)
    p("draws:", len(draws))
    for i, a in enumerate(draws):
        controller.SetFrameEvent(a.eventId, True)
        st = controller.GetPipelineState()
        refl = st.GetShaderReflection(rd.ShaderStage.Vertex)
        p("=== draw %d eid=%d num=%d name=%s" % (i, a.eventId, a.numIndices, a.GetName(controller.GetStructuredFile())))
        # VS output
        try:
            mf = controller.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
            n = min(a.numIndices, 6)
            if mf.vertexResourceId != rd.ResourceId.Null() and n:
                data = controller.GetBufferData(mf.vertexResourceId, mf.vertexByteOffset, mf.vertexByteStride * n)
                for v in range(n):
                    p("  vsout[%d] pos=%s" % (v, floats(data, v * mf.vertexByteStride, 4)))
            else:
                p("  vsout: none", mf.vertexResourceId)
        except Exception as e:
            p("  vsout error", e)
        # VS input attribute 0 (first vertex buffer)
        try:
            vbs = st.GetVBuffers()
            ins = st.GetVertexInputs()
            if vbs and ins:
                vb = vbs[ins[0].vertexBuffer]
                n = min(a.numIndices, 3)
                base = vb.byteOffset + (a.vertexOffset + a.baseVertex) * vb.byteStride
                data = controller.GetBufferData(vb.resourceId, base, vb.byteStride * n)
                for v in range(n):
                    p("  vsin[%d] a0=%s  (stride %d, first %d)" % (v, floats(data, v * vb.byteStride, 4), vb.byteStride, a.vertexOffset))
        except Exception as e:
            p("  vsin error", e)
        # Vertex cbuffer b0
        try:
            if refl and len(refl.constantBlocks):
                desc = st.GetConstantBuffer(rd.ShaderStage.Vertex, 0, 0)
                data = controller.GetBufferData(desc.resourceId, desc.byteOffset + 466 * 16, 4 * 16)
                p("  cb0 @%d+%d: c466=%s c467=%s posscale=%s" % (desc.byteOffset, 466 * 16, floats(data, 0, 4), floats(data, 16, 4),
                  floats(controller.GetBufferData(desc.resourceId, desc.byteOffset + 512 * 16, 16), 0, 4)))
        except Exception as e:
            p("  cb error", e)
    # RD_SAVE=1: after each draw, save its colour target to <dir>/rt_after_<i>.png
    if os.environ.get("RD_SAVE"):
        outdir = os.path.dirname(OUT)
        for i, a in enumerate(draws):
            controller.SetFrameEvent(a.eventId, True)
            st = controller.GetPipelineState()
            tg = [t for t in st.GetOutputTargets() if t.resource != rd.ResourceId.Null()]
            ro = st.GetReadOnlyResources(rd.ShaderStage.Pixel)
            p("draw %d targets=%s ps_srvs=%s" % (i, [str(t.resource) for t in tg],
              [str(r.descriptor.resource) for r in ro][:4] if ro else []))
            if not tg: continue
            ts = rd.TextureSave()
            ts.resourceId = tg[0].resource
            ts.destType = rd.FileType.PNG
            ts.alpha = rd.AlphaMapping.Discard
            fn = os.path.join(outdir, "rt_after_%02d.png" % i)
            p("  save", fn, controller.SaveTexture(ts, fn))
    if os.environ.get("RD_DISASM"):
        k = int(os.environ["RD_DISASM"])
        controller.SetFrameEvent(draws[k].eventId, True)
        st = controller.GetPipelineState()
        refl = st.GetShaderReflection(rd.ShaderStage.Vertex)
        tgt = controller.GetDisassemblyTargets(True)[0]
        p("=== VS disassembly of draw", k, "target", tgt)
        p(controller.DisassembleShader(st.GetGraphicsPipelineObject(), refl, tgt))
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    p(traceback.format_exc())
log.close()
os._exit(0)
