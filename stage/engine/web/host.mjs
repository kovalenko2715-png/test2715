// What Blood may ask of the machine, in a browser: the same calls as host/host.c, over WebGPU, the keys, mouse, controller and Web Audio.
// Everything is a small number that stands for something made here; 0 means nothing. No choices are made in this file: those are Blood's.
// `m` is the hand-over of memory from page.mjs: m.u32(at, n), m.f32(at, n), m.bytes(at, n), m.words(at) for text that ends in a nought.
const SCREEN = 0xFFFFFFFF, WORLD = globalThis;
const [BUFFER, TEXTURE, SAMPLER, SHADER, PIPELINE, BIND, LAYOUT, JOB] = [0, 1, 2, 3, 4, 5, 6, 7];

/// A picture file as the browser unpacks it, with the colours of dots that can be seen through left as they are.
export const unpacked = file => createImageBitmap(new Blob([file]), { premultiplyAlpha: 'none', colorSpaceConversion: 'none' });

export function host(canvas, m, tell) {
  const things = Array.from({ length: 8 }, () => [null]), spare = things.map(() => []), late = []; // late: freed, but the chip may still be at it
  const keep = (kind, p, more = {}) => { const id = spare[kind].pop() ?? things[kind].length; things[kind][id] = { p, ...more }; return id };
  const get = (kind, id) => things[kind][id]?.p;
  let opened, device, context, format, work, pass, jobs, shown, able = 0, faults = 0, waits = [], pictures = 0, lost = '', chip = 'no graphics chip';
  let clock, clockAll, backs = [], asked = [], askedAll = 0, begun = 0, gpuMs = 0, named = '', labels = [], busy = [], onScreen = 0, timed = 0; const costs = new Map(), without = new Set(), label = () => { const n = named; named = ''; return n };
  const fault = text => { if (faults++ < 12) { console.error(text); tell(text) } };
  const formats = f => [format, 'rgba8unorm', 'rgba8unorm-srgb', 'rgba16float', 'depth32float', 'r8unorm', 'r32float', 'rg16float', 'rgba32float', 'r16float', 'rgba32uint'][f];
  // a page that sets `canvas.dataset.samples` to 1 before the start looks at each dot once, not four times: the steadying pass smooths the edges alone. Shaders learn it from SAMPLES
  const one = canvas.dataset.samples == '1', once = code => one ? code.replaceAll('texture_depth_multisampled_2d', 'texture_depth_2d').replace('const SAMPLES = 4u;', 'const SAMPLES = 1u;') : code;
  // pipelines are made by several threads at once: whoever needs them waits for all of them together
  const settle = async () => { while (waits.length) { const w = waits; waits = []; await Promise.all(w) } };

  // ---------- the hand
  const keys = new Uint32Array(8), went = new Uint32Array(8), hand = { mx: 0, my: 0, wheel: 0, buttons: 0, pressed: 0, x: 0, y: 0 };
  const place = c => { const r = { Enter: 40, Escape: 41, Backspace: 42, Tab: 43, Space: 44, Minus: 45, Equal: 46, ArrowRight: 79, ArrowLeft: 80, ArrowDown: 81, ArrowUp: 82, ControlLeft: 224, ShiftLeft: 225, AltLeft: 226, ControlRight: 228, ShiftRight: 229, AltRight: 230, Digit0: 39 }[c]; if (r) return r; let f; if (/^Key[A-Z]$/.test(c)) return c.charCodeAt(3) - 61; if (/^Digit[1-9]$/.test(c)) return +c[5] + 29; if ((f = /^F(\d+)$/.exec(c)) && +f[1] < 13) return +f[1] + 57 };
  // a page that sets `canvas.dataset.lines` never has more lines drawn than that, however fine the screen
  let idle = 0, ratio = 1, finest = 1, held = false, listens = false;
  const measure = () => { ratio = Math.min(finest, (+canvas.dataset.lines || 1e9) / Math.max(1, canvas.clientHeight)); const w = Math.max(1, Math.round(canvas.clientWidth * ratio)), h = Math.max(1, Math.round(canvas.clientHeight * ratio)); if (canvas.width != w || canvas.height != h) { canvas.width = w; canvas.height = h } };
  const listen = () => {
    WORLD.addEventListener('keydown', e => { if (e.target.closest?.('input,select,textarea') || e.metaKey) return; const k = place(e.code); if (k == null) return; if (['Tab', 'Space'].includes(e.code) || e.code.startsWith('Arrow')) e.preventDefault(); if (e.repeat) return; keys[k >> 5] |= 1 << (k & 31); went[k >> 5] |= 1 << (k & 31) });
    WORLD.addEventListener('keyup', e => { const k = place(e.code); if (k != null) keys[k >> 5] &= ~(1 << (k & 31)) });
    WORLD.addEventListener('blur', () => { keys.fill(0); hand.buttons = 0 });
    canvas.addEventListener('pointerdown', e => { hand.buttons |= 1 << e.button; hand.pressed |= 1 << e.button; if (held) canvas.requestPointerLock?.()?.catch?.(() => { }); else canvas.setPointerCapture(e.pointerId); document.activeElement?.blur?.(); ears.wake() });
    WORLD.addEventListener('pointerup', e => { hand.buttons &= ~(1 << e.button) });
    WORLD.addEventListener('pointermove', e => { const r = canvas.getBoundingClientRect(); hand.x = (e.clientX - r.left) * ratio; hand.y = (e.clientY - r.top) * ratio; if (e.target == canvas || document.pointerLockElement == canvas) { hand.mx += e.movementX; hand.my += e.movementY } });
    canvas.addEventListener('wheel', e => { e.preventDefault(); hand.wheel -= e.deltaY / (e.deltaMode ? 3 : 100) }, { passive: false });
    canvas.addEventListener('contextmenu', e => e.preventDefault());
  };

  // ---------- sound
  const sounds = [null], voices = new Map(); let ear, nextVoice = 1;
  const ears = { wake: () => { if (ear?.state == 'suspended') ear.resume() } };
  const muffle = d => 20000 * Math.pow(0.02, Math.min(1, Math.max(0, d)));

  const view = (id, layer, array) => { const t = things[TEXTURE][id]; if (!t) return; const key = t.deep ? 'deep' : array ? 'all' : layer; return t.views[key] ??= t.deep ? t.p.createView() : t.p.createView({ dimension: array ? '2d-array' : '2d', baseArrayLayer: array ? 0 : layer, arrayLayerCount: array ? t.layers : 1 }) };
  // a shader nobody named goes by its number and the function it begins with
  // several ways of drawing may come out of one shader: each has a name of its own
  const called = (name, entry, shader) => name == 'unnamed' ? `unnamed ${shader}: ${entry}` : entry == 'fs' || !entry ? name : `${name} ${entry}`;
  let skip = false; const used = new Set();
  const stamp = () => { const n = begun++; labels[n] = label() || 'unnamed'; busy[n] = false; return clock && n < 32 ? { querySet: clock, beginningOfPassWriteIndex: n * 2, endOfPassWriteIndex: n * 2 + 1 } : undefined };
  const layoutsOf = (at, i) => { const u = m.u32(at + i * 4, 4), ls = []; for (const id of u) { if (!id) break; ls.push(get(LAYOUT, id)) } return device.createPipelineLayout({ bindGroupLayouts: ls }) };
  const slots = (at, n) => Array.from({ length: n }, (_, i) => { const [binding, kind, id, layer] = m.u32(at + i * 16, 4); return { binding, kind, id, layer } });

  const calls = {
    async host_open(title, wide, high, flags) {
      document.title = m.words(title); await settle(); faults = 0; if (!navigator.gpu) return 3;
      const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' }); if (!adapter) return 4;
      const want = ['timestamp-query', 'float32-filterable', 'indirect-first-instance'].filter(f => adapter.features.has(f)), requiredLimits = {};
      for (const k in adapter.limits) if (typeof adapter.limits[k] == 'number' && !/Subgroup/.test(k)) requiredLimits[k] = adapter.limits[k];
      try { device = await adapter.requestDevice({ requiredFeatures: want, requiredLimits }); asked = [] } catch (e) { console.error(e); return 5 }
      able = (want.includes('float32-filterable') ? 1 : 0) | (want.includes('indirect-first-instance') ? 2 : 0);
      device.addEventListener('uncapturederror', e => fault('graphics fault: ' + e.error.message)); device.lost.then(i => { if (i.reason != 'destroyed') { lost = `The graphics chip was lost: ${i.message}`; console.error(lost); tell(lost) } });
      const a = adapter.info; chip = `${a?.vendor ?? ''} ${a?.architecture ?? ''} in the browser`;
      format = navigator.gpu.getPreferredCanvasFormat(); context = canvas.getContext('webgpu'); context.configure({ device, format, alphaMode: 'opaque' });
      if (want.includes('timestamp-query')) { clock = device.createQuerySet({ type: 'timestamp', count: 64 }); clockAll = device.createBuffer({ size: 512, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }); backs = [0, 1, 2].map(() => ({ b: device.createBuffer({ size: 512, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }), free: true })) }
      finest = Math.min(WORLD.devicePixelRatio, +new URLSearchParams(location.search).get('ratio') || 1.5); measure(); if (!listens) listen(); listens = true; return 0;
    },
    host_close() { ear?.close(); device?.destroy() },
    host_chip(at, n) { const b = new TextEncoder().encode(chip).slice(0, n); m.bytes(at, n).set(b); return b.length },
    host_title(at) { document.title = m.words(at) },
    // waits until everything asked for so far is made, so that a fault is known when it is asked for
    async host_faults() { await settle(); return faults },
    host_gpu_ms: () => gpuMs, host_samples: () => one ? 1 : 4,
    host_name(at) { named = m.words(at) }, host_name_text(at, n) { named = m.text(at, n) },
    host_unsaid(way) { console.warn(`${things[PIPELINE][way]?.name}: its things don't say how large they are (round or seen of draw.Sight), so they are sent even behind one's back`) },
    host_hold_mouse(on) { held = !!on; if (!on) document.exitPointerLock?.() },
    host_look(at) {
      measure(); const f = m.f32(at, 10), u = m.u32(at + 40, 24), p = navigator.getGamepads?.().find(g => g?.mapping == 'standard');
      f.set([hand.mx, hand.my, hand.wheel, ...(p ? p.axes.slice(0, 4) : [0, 0, 0, 0]), p?.buttons[6].value ?? 0, p?.buttons[7].value ?? 0, ratio]);
      // the order of the buttons in SDL: A B X Y back guide start sticks shoulders cross
      const bits = p ? [0, 1, 2, 3, 8, 16, 9, 10, 11, 4, 5, 12, 13, 14, 15].reduce((s, b, i) => s | (p.buttons[b]?.pressed ? 1 << i : 0), 0) : 0;
      u.set([canvas.width, canvas.height, hand.buttons, bits, p ? 1 : 0, 0, (document.hasFocus() ? 1 : 0) | (document.pointerLockElement == canvas ? 2 : 0), hand.pressed]); u.set(keys, 8); u.set(went, 16); m.f32(at + 136, 2).set([hand.x, hand.y]);
      went.fill(0); hand.mx = hand.my = hand.wheel = hand.pressed = 0;
    },
    host_able: () => able,
    host_shader(at, n) {
      const code = once(m.text(at, n)), p = device.createShaderModule({ code });
      waits.push(p.getCompilationInfo().then(i => { for (const x of i.messages) if (x.type == 'error') { const l = code.split('\n'); fault(`shader, line ${x.lineNum}: ${x.message}\n${l.slice(Math.max(0, x.lineNum - 2), x.lineNum + 1).join('\n')}`) } }));
      return keep(SHADER, p, { name: label().split('/').pop().replace('.wgsl', '') || 'unnamed' });
    },
    host_buffer(size, usage) { const U = GPUBufferUsage; let u = U.COPY_DST; [U.VERTEX, U.INDEX, U.UNIFORM, U.STORAGE, U.INDIRECT, U.COPY_SRC].forEach((x, i) => { if (usage >> i & 1) u |= x }); return keep(BUFFER, device.createBuffer({ size: Math.max(4, Number(size) + 3 & ~3), usage: u })) },
    host_fill(id, at, data, n) { const b = get(BUFFER, id); if (!b || !n) return; const even = n & ~3; at = Number(at); if (even) device.queue.writeBuffer(b, at, m.bytes(data, even)); if (n > even) { const last = new Uint8Array(4); last.set(m.bytes(data + even, n - even)); device.queue.writeBuffer(b, at + even, last) } },
    host_texture(at) {
      // with one sample colour goes straight into the finished picture, and the big one stays a stub
      let [wide, high, layers, levels, samples, f, usage] = m.u32(at, 7); const U = GPUTextureUsage, deep = !!(usage & 16); if (one && samples > 1) { samples = 1; if (formats(f) != 'depth32float') wide = high = 1 } let u = samples > 1 ? 0 : U.COPY_DST;
      if (usage & 1) u |= U.RENDER_ATTACHMENT; if (usage & 2) u |= U.TEXTURE_BINDING; if (usage & 4) u |= U.COPY_SRC; if (usage & 8) u |= U.STORAGE_BINDING;
      return keep(TEXTURE, device.createTexture({ size: [wide, high, layers || 1], format: formats(f), mipLevelCount: levels || 1, sampleCount: samples || 1, dimension: deep ? '3d' : '2d', usage: u }), { wide, high, layers: layers || 1, deep, views: {} });
    },
    host_paint(id, level, layer, wide, high, data, n) { const t = get(TEXTURE, id); if (!t || !high || n % high) return; device.queue.writeTexture({ texture: t, mipLevel: level, origin: [0, 0, layer] }, m.bytes(data, n), { bytesPerRow: n / high, rowsPerImage: high }, [wide, high, 1]) },
    host_sampler(kind) { const over = kind == 1 || kind > 3, a = over ? 'repeat' : 'clamp-to-edge', f = kind == 3 ? 'nearest' : 'linear'; return keep(SAMPLER, device.createSampler({ addressModeU: a, addressModeV: a, addressModeW: a, magFilter: f, minFilter: f, mipmapFilter: over || !kind ? 'linear' : 'nearest', maxAnisotropy: kind > 3 ? (kind == 4 ? 4 : 2) : kind < 2 ? 8 : 1, ...(kind == 2 ? { compare: 'less-equal' } : {}) })) },
    host_free(kind, id) { const p = id && get(kind, id); if (!p) return; things[kind][id] = null; spare[kind].push(id); if (kind == BUFFER || kind == TEXTURE) late.push([pictures + 3, p]) },
    host_pipeline(at, vs, fs, attributes, n) {
      const [shader, colour, colour2, depth, samples, write, compare, cull, blend, lines] = m.u32(at, 10), bias = m.i32(at + 40, 1)[0], slope = m.f32(at + 44, 1)[0], strides = [...m.u32(at + 48, 4)], [each] = m.u32(at + 64, 1), [cover] = m.u32(at + 84, 1), mod = get(SHADER, shader); if (!mod) return 0;
      const kinds = ['float32', 'float32x2', 'float32x3', 'float32x4', 'uint8x4', 'unorm8x4', 'snorm8x4', 'uint32'], buffers = [];
      for (let i = 0; i < n; i++) { const [slot, f, offset, shaderLocation] = m.u32(attributes + i * 16, 4); for (let s = buffers.length; s <= slot; s++) buffers.push({ arrayStride: strides[s], stepMode: each >> s & 1 ? 'instance' : 'vertex', attributes: [] }); buffers[slot].attributes.push({ format: kinds[f], offset, shaderLocation }) }
      const mix = (srcFactor, dstFactor) => ({ operation: 'add', srcFactor, dstFactor }), b = [undefined, { color: mix('src-alpha', 'one-minus-src-alpha'), alpha: mix('one', 'one-minus-src-alpha') }, { color: mix('src-alpha', 'one'), alpha: mix('zero', 'one') }, { color: mix('one', 'one-minus-src-alpha'), alpha: mix('one', 'one-minus-src-alpha') }][blend == 4 ? 3 : blend]; if (b && (depth || blend == 4)) b.alpha = mix('zero', 'one');
      const targets = colour == SCREEN ? [] : [{ format: formats(colour), ...(b ? { blend: b } : {}) }]; if (targets.length && colour2 != SCREEN) targets.push({ format: formats(colour2) });
      const frag = m.words(fs), vert = m.words(vs), id = keep(PIPELINE, null, { name: called(things[SHADER][shader].name, frag || vert, shader) + (colour == SCREEN ? ' (shadow)' : '') });
      waits.push(device.createRenderPipelineAsync({ label: things[PIPELINE][id].name,
        layout: layoutsOf(at, 17), vertex: { module: mod, entryPoint: vert, buffers }, primitive: { topology: lines ? 'line-list' : 'triangle-list', cullMode: ['none', 'back', 'front'][cull] },
        ...(depth ? { depthStencil: { format: 'depth32float', depthWriteEnabled: !!write, depthCompare: ['always', 'less', 'less-equal', 'greater', 'greater-equal', 'equal'][compare], depthBias: bias, depthBiasSlopeScale: slope } } : {}),
        multisample: { count: one ? 1 : samples || 1, alphaToCoverageEnabled: !!cover && !one }, ...(frag ? { fragment: { module: mod, entryPoint: frag, targets } } : {})
      }).then(p => { things[PIPELINE][id].p = p }, e => fault('a way to draw does not fit: ' + e.message)));
      return id;
    },
    host_layout(at, n) {
      const S = GPUShaderStage, all = S.VERTEX | S.FRAGMENT | S.COMPUTE;
      return keep(LAYOUT, device.createBindGroupLayout({ entries: slots(at, n).map(({ binding, kind, layer }) => ({ binding, visibility: [9, 10, 12].includes(kind) ? S.COMPUTE : all, ...[
        { buffer: { type: 'uniform' } }, { texture: { sampleType: 'float' } }, { sampler: { type: 'filtering' } }, { buffer: { type: 'read-only-storage' } }, { texture: { sampleType: 'float', viewDimension: '2d-array' } }, { texture: { sampleType: 'depth' } }, { texture: { sampleType: 'depth', viewDimension: '2d-array' } }, { sampler: { type: 'comparison' } }, { texture: { sampleType: 'depth', multisampled: !one } },
        { buffer: { type: 'storage' } }, { storageTexture: { access: 'write-only', format: formats(layer) } }, { texture: { sampleType: 'float', viewDimension: '3d' } }, { storageTexture: { access: 'write-only', format: formats(layer), viewDimension: '3d' } }, { texture: { sampleType: 'unfilterable-float' } }, { texture: { sampleType: 'uint' } }][kind] })) }));
    },
    host_bind(layout, at, n) { const l = get(LAYOUT, layout); if (!l) return 0; return keep(BIND, device.createBindGroup({ layout: l, entries: slots(at, n).map(({ binding, kind: k, id, layer }) => ({ binding, resource: k == 0 || k == 3 || k == 9 ? { buffer: get(BUFFER, id) } : k == 2 || k == 7 ? get(SAMPLER, id) : view(id, k == 10 ? 0 : layer, k == 4 || k == 6) })) })) },
    // waits for the next picture of the screen. Between this and host_end nothing may be waited for: the browser takes the screen away again
    async host_begin(screen) {
      // without a screen to wait for, answers from the chip would never find a moment to come in
      if (!screen && asked.some(q => q.state == 1)) await new Promise(r => setTimeout(r));
      const from = performance.now(); await settle(); if (screen) { await new Promise(requestAnimationFrame); idle += performance.now() - from }
      pictures++; if (screen) onScreen++; while (late.length && late[0][0] <= pictures) late.shift()[1].destroy();
      begun = 0; shown = screen ? context.getCurrentTexture().createView() : null; work = device.createCommandEncoder(); return 1;
    },
    host_pass(at) {
      const [colour, resolve, colour2, depth, layer, keepDepth, keepColour] = m.u32(at, 7), [far, ...clear] = m.f32(at + 28, 5), colorAttachments = [];
      if (colour) colorAttachments.push({ view: colour == SCREEN ? shown : view(one && resolve || colour, 0), loadOp: keepColour ? 'load' : 'clear', storeOp: resolve && !one ? 'discard' : 'store', clearValue: clear, ...(resolve && !one ? { resolveTarget: view(resolve, 0) } : {}) });
      if (colour2) colorAttachments.push({ view: view(colour2, 0), loadOp: 'clear', storeOp: 'store' });
      pass = work.beginRenderPass({ colorAttachments, ...(depth ? { depthStencilAttachment: { view: view(depth, layer), depthLoadOp: keepDepth ? 'load' : 'clear', depthStoreOp: 'store', depthClearValue: far } } : {}), timestampWrites: stamp() });
    },
    host_only(left, top, wide, high) { pass.setScissorRect(left, top, wide, high) },
    host_use(id) { const p = get(PIPELINE, id); skip = without.size > 0 && (without.has(things[PIPELINE][id]?.name) || without.has('pass: ' + labels[begun - 1])); if (p) { used.add(things[PIPELINE][id].name); pass.setPipeline(p) } },
    host_set(group, id) { const b = get(BIND, id); if (b) (jobs ?? pass).setBindGroup(group, b) },
    host_points(slot, id) { const b = get(BUFFER, id); if (b) pass.setVertexBuffer(slot, b) },
    host_order(id, wide) { const b = get(BUFFER, id); if (b) pass.setIndexBuffer(b, wide ? 'uint32' : 'uint16') },
    host_draw(count, times) { if (!skip) busy[begun - 1] = true, pass.draw(count, times) },
    host_draw_order(count, times, first) { if (!skip) busy[begun - 1] = true, pass.drawIndexed(count, times, first) },
    host_draw_counted(id, at, ordered) { const b = get(BUFFER, id); if (b && !skip) busy[begun - 1] = true, ordered ? pass.drawIndexedIndirect(b, Number(at)) : pass.drawIndirect(b, Number(at)) },
    host_job(at, entry) { const mod = get(SHADER, m.u32(at, 1)[0]); if (!mod) return 0; const id = keep(JOB, null, { name: called(things[SHADER][m.u32(at, 1)[0]].name, m.words(entry), m.u32(at, 1)[0]) + ' (job)' }); waits.push(device.createComputePipelineAsync({ layout: layoutsOf(at, 1), compute: { module: mod, entryPoint: m.words(entry) } }).then(p => { things[JOB][id].p = p }, e => fault('a job does not fit: ' + e.message))); return id },
    host_jobs() { jobs = work.beginComputePass({ timestampWrites: stamp() }) },
    host_use_job(id) { const p = get(JOB, id); skip = without.size > 0 && (without.has(things[JOB][id]?.name) || without.has('pass: ' + labels[begun - 1])); if (p) used.add(things[JOB][id].name), jobs.setPipeline(p) },
    host_go(x, y, z) { if (!skip) busy[begun - 1] = true, jobs.dispatchWorkgroups(x, y, z) },
    host_jobs_end() { jobs.end(); jobs = null },
    host_pass_end() { pass.end(); pass = null },
    host_end() {
      const n = Math.min(begun, 32), back = clock && n ? backs.find(b => b.free) : null;
      if (back) { back.free = false; work.resolveQuerySet(clock, 0, n * 2, clockAll, 0); work.copyBufferToBuffer(clockAll, 0, back.b, 0, 512) }
      device.queue.submit([work.finish()]); work = null;
      for (const q of asked) if (q.state == 3) { q.state = 1; q.b.mapAsync(GPUMapMode.READ).then(() => { q.state = 2 }, () => { q.state = 0 }) }
      const names = labels.slice(0, n), did = busy.slice(0, n), drawn = !!shown; // jobs that run without a picture have a host_end too: the total is that of whole pictures
      if (back) back.b.mapAsync(GPUMapMode.READ).then(() => {
        const t = new BigUint64Array(back.b.getMappedRange()).slice(0, n * 2), sum = new Map(); back.b.unmap(); back.free = true; let low = 0n, high = 0n;
        // a pass in which nothing was drawn leaves an old time behind: it doesn't count. And one may begin while the pass before still runs: only what it adds after that one's end is its own
        names.forEach((k, i) => { const a = t[i * 2], b = t[i * 2 + 1]; if (!did[i] || !a || b < a) return; if (!low || a < low) low = a; const from = a > high ? a : high; sum.set(k, (sum.get(k) ?? 0) + (b > from ? Number(b - from) / 1e6 : 0)); if (b > high) high = b });
        if (drawn) { if (high) { gpuMs = Number(high - low) / 1e6; timed++ } for (const k of costs.keys()) if (!sum.has(k) && !costs.get(k).apart) sum.set(k, 0) }
        for (const [k, v] of sum) { const c = costs.get(k); if (c) c.last = onScreen, c.ms += (v - c.ms) * .05; else costs.set(k, { ms: v, apart: !drawn, last: onScreen }) }
      }, () => { });
    },
    // what a buffer holds at this point of the picture, to be told a few pictures later. Nobody waits. 0: too many questions underway
    host_ask(id) {
      const from = get(BUFFER, id); if (!from || !work) return 0; let q = asked.find(q => !q.state && q.b.size == from.size);
      if (!q) { const i = asked.findIndex(q => !q.state); if (asked.length >= 32) { if (i < 0) return 0; asked.splice(i, 1)[0].b.destroy() } asked.push(q = { b: device.createBuffer({ size: from.size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) }) }
      work.copyBufferToBuffer(from, 0, q.b, 0, from.size); q.of = id; q.state = 3; return q.number = ++askedAll;
    },
    // the newest answer of this buffer that has come in, once; older ones are dropped. 0: nothing new
    host_told(id, at, n) {
      const here = asked.filter(q => q.state == 2 && q.of == id); if (!here.length) return 0; const best = here.reduce((a, b) => b.number > a.number ? b : a);
      m.bytes(at, n).set(new Uint8Array(best.b.getMappedRange()).subarray(0, n)); for (const q of here) { q.b.unmap(); q.state = 0 } return best.number;
    },
    // over the chip, not over a canvas: a canvas loses the colour of dots that can be seen through
    async host_picture(file, n, size) {
      let p; try { p = await m.unpacked?.(n) ?? await unpacked(m.bytes(file, n).slice()) } catch { return 0 }
      // `canvas.dataset.most`: no paint comes in wider or higher than this, for a phone's memory. A body's paint is square. A sheet of photographs, of creatures or of trees, isn't, and is cut by the dot, so it stays as it is
      const most = +canvas.dataset.most || 1 / 0, over = Math.max(p.width, p.height) / most; if (over > 1 && p.width == p.height) { const all = p; p = await createImageBitmap(all, { resizeWidth: Math.round(all.width / over), resizeHeight: Math.round(all.height / over), resizeQuality: 'medium', premultiplyAlpha: 'none', colorSpaceConversion: 'none' }); all.close() }
      const { width: w, height: h } = p, row = w * 4 + 255 & ~255, limit = device.limits; if (Math.max(w, h) > limit.maxTextureDimension2D || row * h > limit.maxBufferSize) return 0;
      const t = device.createTexture({ size: [w, h], format: 'rgba8unorm', usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.RENDER_ATTACHMENT }), b = device.createBuffer({ size: row * h, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }), e = device.createCommandEncoder();
      device.queue.copyExternalImageToTexture({ source: p }, { texture: t, premultipliedAlpha: false }, [w, h]); e.copyTextureToBuffer({ texture: t }, { buffer: b, bytesPerRow: row }, [w, h]); device.queue.submit([e.finish()]); await b.mapAsync(GPUMapMode.READ);
      const from = new Uint8Array(b.getMappedRange()); opened = new Uint8Array(w * h * 4); for (let y = 0; y < h; y++) opened.set(from.subarray(y * row, y * row + w * 4), y * w * 4); b.destroy(); t.destroy(); p.close(); m.u32(size, 2).set([w, h]); return 1;
    },
    host_picture_take(at, n) { if (opened) m.bytes(at, n).set(opened.subarray(0, n)); opened = null },
    async host_read(id, at, n) {
      const t = things[TEXTURE][id]; if (!t || n < t.wide * t.high * 4) return 0; const row = t.wide * 4 + 255 & ~255, b = device.createBuffer({ size: row * t.high, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }), e = device.createCommandEncoder();
      e.copyTextureToBuffer({ texture: t.p }, { buffer: b, bytesPerRow: row }, [t.wide, t.high]); device.queue.submit([e.finish()]); await b.mapAsync(GPUMapMode.READ);
      const from = new Uint8Array(b.getMappedRange()), to = m.bytes(at, n); for (let y = 0; y < t.high; y++) to.set(from.subarray(y * row, y * row + t.wide * 4), y * t.wide * 4); b.destroy(); return 1;
    },
    host_sound(at, n, rate) { ear ??= new AudioContext(); const pcm = new Int16Array(m.bytes(at, n & ~1).slice().buffer), b = ear.createBuffer(1, Math.max(1, pcm.length), rate), a = b.getChannelData(0); for (let i = 0; i < pcm.length; i++) a[i] = pcm[i] / 32768; return sounds.push(b) - 1 },
    host_play(at) {
      const [sound] = m.u32(at, 1), [loud, side, speed, dull, wait] = m.f32(at + 4, 5), [again] = m.u32(at + 24, 1), b = sounds[sound]; if (!b || ear.state != 'running') return 0;
      const s = ear.createBufferSource(), low = ear.createBiquadFilter(), pan = ear.createStereoPanner(), gain = ear.createGain(), id = nextVoice++; s.buffer = b; s.loop = !!again; s.playbackRate.value = speed; low.frequency.value = muffle(dull); pan.pan.value = side; gain.gain.value = loud;
      s.connect(low).connect(pan).connect(gain).connect(ear.destination); s.start(ear.currentTime + wait); s.onended = () => voices.delete(id); voices.set(id, { s, low, pan, gain }); return id;
    },
    host_voice(id, loud, side, dull) { const v = voices.get(id); if (!v) return; const t = ear.currentTime; v.gain.gain.setTargetAtTime(loud, t, .02); v.pan.pan.setTargetAtTime(side, t, .02); v.low.frequency.setTargetAtTime(muffle(dull), t, .02) },
    host_hush(id, seconds) { const v = voices.get(id); if (!v) return; const s = Math.max(.005, seconds); v.gain.gain.setTargetAtTime(0, ear.currentTime, s / 4); v.s.stop(ear.currentTime + s) },
    host_ears(on) { if (on) { ear ??= new AudioContext(); ears.wake() } else ear?.suspend(); return 1 },
    host_mix(at, n) { m.f32(at, n).fill(0) },
  };
  // for the page and its tools, not for Blood: what each pass costs, and what may be left out to see what it costs. `n` counts the pictures timed. `lost` says why the chip is gone: from then on every picture is black
  Object.defineProperty(calls, 'cost', { value: { costs, without, used, get ms() { return gpuMs }, get n() { return timed }, get pictures() { return onScreen }, get idle() { return idle }, get lost() { return lost } } });
  return calls;
}
