"""Dump one or more draws' state from a RenderDoc capture (ours: D3D12, RPCS3: Vulkan).

    qrenderdoc.exe --python tools/rpcs3ref/inspect_draw.py
    env RDREF_RDC=<capture.rdc>  RDREF_EIDS=<eid>[,<eid>...]
    RDREF_SAVETEX=1 saves mip zero. RDREF_SAVETEX=all saves every mip.

Writes <capture>_x/draw_<eid>.txt: viewport/scissor, raster, depth, blend, bound
shaders, and the vertex shader's clip-space output (position range, how many
vertices land inside the view volume, the first few positions).
"""
import os, struct, traceback
import renderdoc as rd

RDC = os.environ['RDREF_RDC']
OUT = os.path.splitext(RDC)[0] + '_x'
os.makedirs(OUT, exist_ok=True)


def dump(ctrl, eid, f):
    ctrl.SetFrameEvent(eid, True)
    ps = ctrl.GetPipelineState()
    api = ctrl.GetAPIProperties().pipelineType
    w = lambda *a: f.write(' '.join(str(x) for x in a) + '\n')
    w('eid', eid, 'api', api)
    try:
        v = ps.GetViewport(0); w('viewport', v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth)
        s = ps.GetScissor(0); w('scissor', s.x, s.y, s.width, s.height, s.enabled)
    except Exception as e: w('viewport err', e)
    if api == rd.GraphicsAPI.D3D12:
        d = ctrl.GetD3D12PipelineState()
        r = d.rasterizer.state
        w('raster cull', r.cullMode, 'frontCCW', r.frontCCW, 'fill', r.fillMode, 'depthClip', r.depthClip)
        ds = d.outputMerger.depthStencilState
        w('depth test', ds.depthEnable, 'write', ds.depthWrites, 'func', ds.depthFunction,
          'stencil', ds.stencilEnable)
        for i, b in enumerate(d.outputMerger.blendState.blends[:1]):
            w('blend', b.enabled, 'color', b.colorBlend.source, b.colorBlend.destination, b.colorBlend.operation,
              'alpha', b.alphaBlend.source, b.alphaBlend.destination, 'mask', b.writeMask)
    else:
        d = ctrl.GetVulkanPipelineState()
        r = d.rasterizer
        w('raster cull', r.cullMode, 'frontCCW', r.frontCCW, 'fill', r.fillMode, 'depthClamp', r.depthClampEnable,
          'discard', r.rasterizerDiscardEnable)
        ds = d.depthStencil
        w('depth test', ds.depthTestEnable, 'write', ds.depthWriteEnable, 'func', ds.depthFunction,
          'bounds', ds.depthBoundsEnable, ds.minDepthBounds, ds.maxDepthBounds, 'stencil', ds.stencilTestEnable)
        for b in d.colorBlend.blends[:1]:
            w('blend', b.enabled, 'color', b.colorBlend.source, b.colorBlend.destination, b.colorBlend.operation,
              'alpha', b.alphaBlend.source, b.alphaBlend.destination, 'mask', b.writeMask)
    # pixel-shader textures and samplers
    try:
        texs = {t.resourceId: t for t in ctrl.GetTextures()}
        for u in ps.GetReadOnlyResources(rd.ShaderStage.Pixel, False):
            rid = u.descriptor.resource
            t = texs.get(rid)
            if t is None: continue
            w('  tex slot %s: %dx%d mips %d fmt %s' % (u.access.index, t.width, t.height, t.mips, t.format.Name()))
            if os.environ.get('RDREF_SAVETEX'):
                ts = rd.TextureSave(); ts.resourceId = rid; ts.destType = rd.FileType.PNG
                ts.slice.sliceIndex = 0; ts.alpha = rd.AlphaMapping.Preserve
                levels = t.mips if os.environ['RDREF_SAVETEX'] == 'all' else 1
                for mip in range(levels):
                    ts.mip = mip
                    suffix = '_mip%d' % mip if mip else ''
                    ctrl.SaveTexture(ts, os.path.join(OUT, 'draw_%d_t%s%s.png' % (eid, u.access.index, suffix)))
            sd = getattr(u, 'sampler', None)   # Vulkan combined image-sampler
            if sd is not None and getattr(sd, 'filter', None) is not None and api != rd.GraphicsAPI.D3D12:
                w('    combined smp: filter min %s mag %s mip %s  addr %s %s  lod %.2f..%.2f bias %.2f' % (
                    sd.filter.minify, sd.filter.magnify, sd.filter.mip, sd.addressU, sd.addressV,
                    sd.minLOD, sd.maxLOD, sd.mipBias))
        for u in ps.GetSamplers(rd.ShaderStage.Pixel, False):
            sd = u.sampler
            w('  smp slot %s: filter min %s mag %s mip %s aniso %s  addr %s %s  lod %.2f..%.2f bias %.2f' % (
                u.access.index, sd.filter.minify, sd.filter.magnify, sd.filter.mip, sd.maxAnisotropy,
                sd.addressU, sd.addressV, sd.minLOD, sd.maxLOD, sd.mipBias))
    except Exception:
        w('tex err', traceback.format_exc())
    if os.environ.get('RDREF_DISASM'):
        try:
            refl = ps.GetShaderReflection(rd.ShaderStage.Pixel)
            src = ''
            if refl and refl.debugInfo and len(refl.debugInfo.files):
                src = refl.debugInfo.files[0].contents
            if not src and refl:
                tgt = ctrl.GetDisassemblyTargets(True)[0]
                src = ctrl.DisassembleShader(ps.GetGraphicsPipelineObject(), refl, tgt)
            w('--- pixel shader ---'); f.write(src + '\n--- end ---\n')
        except Exception:
            w('disasm err', traceback.format_exc())
    act = ctrl.GetRootActions()
    # post-VS clip positions
    try:
        m = ctrl.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
        if m.vertexResourceId != rd.ResourceId.Null() and m.numIndices:
            data = ctrl.GetBufferData(m.vertexResourceId, m.vertexByteOffset, 0)
            n = min(m.numIndices, len(data) // max(1, m.vertexByteStride))
            pos = []
            for i in range(n):
                o = i * m.vertexByteStride
                pos.append(struct.unpack_from('4f', data, o))
            inside = sum(1 for x, y, z, ww in pos if ww > 0 and abs(x) <= ww and abs(y) <= ww and 0 <= z <= ww)
            behind = sum(1 for p in pos if p[3] <= 0)
            w('postvs verts', n, 'stride', m.vertexByteStride, 'inside', inside, 'w<=0', behind)
            for k in range(4):
                vals = [p[k] for p in pos]
                w('  comp', 'xyzw'[k], 'min %.4g max %.4g' % (min(vals), max(vals)))
            for p in pos[:6]:
                w('  pos', ' '.join('%.4g' % c for c in p), ' ndc z %.4g' % (p[2] / p[3] if p[3] else 0))
        else:
            w('postvs none')
    except Exception:
        w('postvs err', traceback.format_exc())


def pixel_history(ctrl, eid, xy, f):
    ctrl.SetFrameEvent(eid, True)
    ps = ctrl.GetPipelineState()
    rt = ps.GetOutputTargets()[0]
    rid = rt.resource if hasattr(rt, 'resource') else rt.resourceId
    x, y = xy
    hist = ctrl.PixelHistory(rid, x, y, rd.Subresource(0, 0, 0), rd.CompType.Typeless)
    f.write('pixel history (%d,%d), %d events:\n' % (x, y, len(hist)))
    for h in hist:
        if not os.environ.get('RDREF_FULL_HISTORY') and abs(h.eventId - eid) > 40: continue
        flags = [n for n in ('sampleMasked', 'backfaceCulled', 'depthClipped', 'depthBoundsFailed', 'viewClipped',
                             'scissorClipped', 'shaderDiscarded', 'depthTestFailed', 'stencilTestFailed', 'unboundPS',
                             'predicationSkipped') if getattr(h, n, False)]
        so = h.shaderOut.col.floatValue[:4] if h.shaderOut else None
        f.write('  eid %d prim %d passed=%s flags=%s preDepth=%.5f postDepth=%.5f shaderOut=%s shaderDepth=%.5f\n'
                % (h.eventId, h.primitiveID, h.Passed(), flags, h.preMod.depth, h.postMod.depth,
                   ['%.3f' % c for c in so] if so else None, h.shaderOut.depth))


def main():
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, '', None) != rd.ResultCode.Succeeded: return
    st, ctrl = cap.OpenCapture(rd.ReplayOptions(), None)
    if st != rd.ResultCode.Succeeded: return
    for e in os.environ['RDREF_EIDS'].split(','):
        eid = int(e)
        with open(os.path.join(OUT, 'draw_%d.txt' % eid), 'w') as f:
            try: dump(ctrl, eid, f)
            except Exception: f.write(traceback.format_exc())
            px = os.environ.get('RDREF_PIXEL')
            if px:
                try: pixel_history(ctrl, eid, tuple(int(v) for v in px.split(',')), f)
                except Exception: f.write(traceback.format_exc())
    ctrl.Shutdown(); cap.Shutdown()


try:
    main()
except Exception:
    open(os.path.join(OUT, 'inspect_err.txt'), 'w').write(traceback.format_exc())
os._exit(0)
