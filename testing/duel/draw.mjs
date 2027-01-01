// Draws finished figures with the skeleton at work, two at a time: a small renderer of its own, because the stage's program can only show one file and has no source here.
// What is under the floor is painted red.
import { pose, skinned, times } from './figure.mjs';
const MOST = 72;
const VS = `#version 300 es
layout(location=0) in vec3 at; layout(location=1) in vec3 up; layout(location=2) in vec2 uv; layout(location=3) in vec4 bones; layout(location=4) in vec4 share; layout(location=5) in vec4 tint;
uniform mat4 bone[${MOST}], view, lies; uniform bool bends; uniform vec3 go; uniform vec4 flat_; out vec3 P, N; out vec2 T; out vec4 C;
void main(){ mat4 m = bends ? bone[int(bones.x)]*share.x+bone[int(bones.y)]*share.y+bone[int(bones.z)]*share.z+bone[int(bones.w)]*share.w : lies;
  vec4 p = m*vec4(at,1.); p.xyz += go; if(flat_.w>0.){ p.xyz -= flat_.xyz*(p.y/flat_.y); p.y = .002; } P=p.xyz; N=mat3(m)*up; T=uv; C=tint; gl_Position=view*vec4(p.xyz,1.); }`;
const FS = `#version 300 es
precision highp float; in vec3 P,N; in vec2 T; in vec4 C; uniform vec4 colour, flat_; uniform vec3 eye; uniform float rough, metal; uniform bool painted, bumpy, wears; uniform sampler2D paint, bump, wear; out vec4 o;
vec3 lit(vec3 l,vec3 c,vec3 n,vec3 v,vec3 b,float r,float m){ vec3 h=normalize(l+v); float d=max(dot(n,l),0.), a=r*r, k=max(dot(n,h),0.), q=k*k*(a*a-1.)+1., s=a*a/(3.14*q*q+1e-4)*.25/(max(dot(n,v),.1)*.7+.3); return c*d*(b*(1.-m)+mix(vec3(.04),b,m)*min(s,6.)); }
void main(){ if(flat_.w>0.){ o=vec4(0,0,0,.42); return; }
  vec3 n=normalize(N), v=normalize(eye-P), b=colour.rgb*C.rgb; if(!gl_FrontFacing) n=-n; float r=rough, m=metal;
  if(painted) b*=pow(texture(paint,T).rgb,vec3(2.2));
  if(wears){ vec3 w=texture(wear,T).rgb; r*=w.g; m*=w.b; }
  if(bumpy){ vec3 px=dFdx(P), py=dFdy(P); vec2 tx=dFdx(T), ty=dFdy(T); vec3 t=px*ty.y-py*tx.y, k=-px*ty.x+py*tx.x; float s=inversesqrt(max(dot(t,t),dot(k,k))+1e-20); if(!gl_FrontFacing){} vec3 q=texture(bump,T).xyz*2.-1.; float w=sign(dot(cross(px,py),n))*sign(tx.x*ty.y-tx.y*ty.x); n=normalize(mat3(t*s*w*sign(dot(cross(px,py),n)),-k*s*w*sign(dot(cross(px,py),n)),n)*q); }
  r=clamp(r,.12,1.); vec3 c=lit(normalize(vec3(.5,1.,.7)),vec3(3.1,2.95,2.7),n,v,b,r,m)+lit(normalize(vec3(-.9,.35,-.5)),vec3(.9,1.05,1.3),n,v,b,r,m)+b*mix(vec3(.24,.21,.19),vec3(.5,.55,.62),n.y*.5+.5);
  c=c/(1.+c*.32); if(P.y<-.002) c=mix(vec3(1.,.05,.02),c,.12); o=vec4(pow(c,vec3(1./2.2)),1.); }`;
const GV = `#version 300 es
layout(location=0) in vec2 at; uniform mat4 view; uniform vec3 mid; out vec3 P; void main(){ P=vec3(at.x*9.+mid.x,0.,at.y*9.+mid.z); gl_Position=view*vec4(P,1.); }`;
const GF = `#version 300 es
precision highp float; in vec3 P; uniform vec3 mid; out vec4 o; float line(vec2 p,float w){ vec2 d=fwidth(p), g=abs(fract(p-.5)-.5)/d; return 1.-clamp(min(g.x,g.y)-w,0.,1.); }
void main(){ float far=smoothstep(7.5,2.5,distance(P.xz,mid.xz)); vec3 c=mix(vec3(.235,.25,.262),vec3(.36,.38,.39),line(P.xz*2.,0.)*.55); c=mix(c,vec3(.52,.54,.54),line(P.xz*.5,.3)*.6); o=vec4(c,far*.74); }`;
const LINE_V = `#version 300 es
layout(location=0) in vec4 at; uniform mat4 view; out float a; void main(){ a=at.w; gl_Position=view*vec4(at.xyz,1.); }`, LINE_F = `#version 300 es
precision highp float; in float a; uniform vec3 colour; out vec4 o; void main(){ o=vec4(colour,a); }`;

export const look = (eye, to, fov, wide) => {
  const n = v => { const l = Math.hypot(...v); return v.map(x => x / l) }, x3 = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]], dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const z = n(eye.map((v, i) => v - to[i])), x = n(x3([0, 1, 0], z)), y = x3(z, x), f = 1 / Math.tan(fov / 2), near = .05, away = 60;
  return times(new Float32Array([f / wide, 0, 0, 0, 0, f, 0, 0, 0, 0, (away + near) / (near - away), -1, 0, 0, 2 * away * near / (near - away), 0]), new Float32Array([x[0], y[0], z[0], 0, x[1], y[1], z[1], 0, x[2], y[2], z[2], 0, -dot(x, eye), -dot(y, eye), -dot(z, eye), 1]));
};

export function painter(canvas) {
  const g = canvas.getContext('webgl2', { antialias: true, stencil: true, preserveDrawingBuffer: true }); if (!g) return null;
  const program = (v, f) => { const p = g.createProgram(); for (const [k, s] of [[g.VERTEX_SHADER, v], [g.FRAGMENT_SHADER, f]]) { const h = g.createShader(k); g.shaderSource(h, s); g.compileShader(h); if (!g.getShaderParameter(h, g.COMPILE_STATUS)) throw Error(g.getShaderInfoLog(h)); g.attachShader(p, h) } g.linkProgram(p); const at = {}; return { p, u: n => at[n] ??= g.getUniformLocation(p, n) } };
  const body = program(VS, FS), ground = program(GV, GF), line = program(LINE_V, LINE_F), quad = g.createVertexArray(), trail = g.createVertexArray(), ink = g.createBuffer();
  g.bindVertexArray(quad); g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer()); g.bufferData(g.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), g.STATIC_DRAW); g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 2, g.FLOAT, false, 0, 0);
  g.bindVertexArray(trail); g.bindBuffer(g.ARRAY_BUFFER, ink); g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 4, g.FLOAT, false, 0, 0);
  /// Puts a figure onto the graphics card.
  const load = async f => {
    const pictures = new Map(), picture = i => { if (i == null) return null; if (!pictures.has(i)) pictures.set(i, (async () => { const b = f.picture(i); if (!b) return null; const im = await createImageBitmap(b), t = g.createTexture(); g.bindTexture(g.TEXTURE_2D, t); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, im); g.generateMipmap(g.TEXTURE_2D); g.texParameteri(g.TEXTURE_2D, g.TEXTURE_MIN_FILTER, g.LINEAR_MIPMAP_LINEAR); return t })()); return pictures.get(i) };
    const parts = []; for (const p of f.parts) {
      const a = g.createVertexArray(); g.bindVertexArray(a); const put = (i, d, n) => { if (!d) { g.disableVertexAttribArray(i); return } g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer()); g.bufferData(g.ARRAY_BUFFER, Float32Array.from(d), g.STATIC_DRAW); g.enableVertexAttribArray(i); g.vertexAttribPointer(i, n, g.FLOAT, false, 0, 0) };
      put(0, p.POSITION, 3); put(1, p.NORMAL, 3); put(2, p.TEXCOORD_0, 2); put(3, p.JOINTS_0, 4); put(4, p.WEIGHTS_0, 4); put(5, p.COLOR_0, p.wide || 4);
      g.bindBuffer(g.ELEMENT_ARRAY_BUFFER, g.createBuffer()); g.bufferData(g.ELEMENT_ARRAY_BUFFER, Uint32Array.from(p.order), g.STATIC_DRAW);
      const m = p.material, r = m.pbrMetallicRoughness ?? {}; parts.push({ a, n: p.order.length, tinted: !!p.COLOR_0, skin: p.skin, node: p.node, colour: r.baseColorFactor ?? [1, 1, 1, 1], rough: r.roughnessFactor ?? 1, metal: r.metallicFactor ?? 1, paint: await picture(r.baseColorTexture?.index), bump: await picture(m.normalTexture?.index), wear: await picture(r.metallicRoughnessTexture?.index) });
    }
    return parts;
  };
  /// sides: [{ box: [x, y, w, h] in dots, eye, to, f, parts, move, t, go, trail: [[x, y, z, a], ...], colour }]
  const draw = sides => {
    g.disable(g.SCISSOR_TEST); g.clearColor(.063, .071, .078, 1); g.clearStencil(0); g.clear(g.COLOR_BUFFER_BIT | g.DEPTH_BUFFER_BIT | g.STENCIL_BUFFER_BIT); g.enable(g.DEPTH_TEST);
    for (const s of sides) {
      g.viewport(...s.box); const view = look(s.eye, s.to, .62, s.box[2] / s.box[3]), all = pose(s.f, s.move, s.t), skins = s.f.skins.map((_, i) => { const o = new Float32Array(16 * MOST); skinned(s.f, all, i).forEach((m, k) => o.set(m, k * 16)); return o });
      const figure = shade => { g.useProgram(body.p); g.uniformMatrix4fv(body.u('view'), false, view); g.uniform3fv(body.u('eye'), s.eye); g.uniform3fv(body.u('go'), s.go); g.uniform4f(body.u('flat_'), .5, 1, .7, shade ? 1 : 0); g.uniform1i(body.u('paint'), 0); g.uniform1i(body.u('bump'), 1); g.uniform1i(body.u('wear'), 2);
        for (const p of s.parts) { g.bindVertexArray(p.a); if (!p.tinted) g.vertexAttrib4f(5, 1, 1, 1, 1); g.uniform1i(body.u('bends'), p.skin >= 0); if (p.skin >= 0) g.uniformMatrix4fv(body.u('bone'), false, skins[p.skin]); else g.uniformMatrix4fv(body.u('lies'), false, all[p.node]);
          g.uniform4fv(body.u('colour'), p.colour); g.uniform1f(body.u('rough'), p.rough); g.uniform1f(body.u('metal'), p.metal); [['painted', p.paint], ['bumpy', p.bump], ['wears', p.wear]].forEach(([n, t], i) => { g.uniform1i(body.u(n), !!t); g.activeTexture(g.TEXTURE0 + i); g.bindTexture(g.TEXTURE_2D, t) });
          g.drawElements(g.TRIANGLES, p.n, g.UNSIGNED_INT, 0) } };
      g.disable(g.BLEND); figure(false); g.enable(g.BLEND); g.blendFunc(g.SRC_ALPHA, g.ONE_MINUS_SRC_ALPHA);
      g.useProgram(ground.p); g.uniformMatrix4fv(ground.u('view'), false, view); g.uniform3fv(ground.u('mid'), s.to); g.bindVertexArray(quad); g.depthMask(false); g.drawArrays(g.TRIANGLE_STRIP, 0, 4);
      g.enable(g.STENCIL_TEST); g.stencilFunc(g.EQUAL, 0, 255); g.stencilOp(g.KEEP, g.KEEP, g.INCR); figure(true); g.disable(g.STENCIL_TEST);
      if (s.trail?.length > 1) { g.useProgram(line.p); g.uniformMatrix4fv(line.u('view'), false, view); g.uniform3fv(line.u('colour'), s.colour); g.bindVertexArray(trail); g.bindBuffer(g.ARRAY_BUFFER, ink); g.bufferData(g.ARRAY_BUFFER, new Float32Array(s.trail.flat()), g.DYNAMIC_DRAW); g.drawArrays(g.LINE_STRIP, 0, s.trail.length) }
      g.depthMask(true);
    }
  };
  return { load, draw };
}
