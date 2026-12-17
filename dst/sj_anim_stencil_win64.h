/* GLES2 stencil writer and whole-animation fade for Build 765779. Include after
** sj_mesh_expand(). Each pass starts with DST's render state, the
** stock program's POS2D_UV and the animation's atlas units bound. */
#ifndef SJ_ANIM_STENCIL_WIN64_H
#define SJ_ANIM_STENCIL_WIN64_H

typedef struct {
  unsigned (*GetError)(void);
  const unsigned char *(*GetString)(unsigned);
  void (*GetShaderInfoLog)(unsigned, int, int *, char *);
  void (*GetProgramInfoLog)(unsigned, int, int *, char *);
  void (*GetBooleanv)(unsigned, unsigned char *);
  void (*GetFloatv)(unsigned, float *);
  unsigned char (*IsEnabled)(unsigned);
  void (*Enable)(unsigned), (*Disable)(unsigned);
  void (*Scissor)(int, int, int, int);
  void (*ColorMask)(unsigned char, unsigned char, unsigned char, unsigned char);
  void (*ClearColor)(float, float, float, float);
  void (*Clear)(unsigned);
  void (*StencilFuncSeparate)(unsigned, unsigned, int, unsigned);
  void (*StencilOpSeparate)(unsigned, unsigned, unsigned, unsigned);
  void (*StencilMaskSeparate)(unsigned, unsigned);
  void (*ActiveTexture)(unsigned);
  void (*GenTextures)(int, unsigned *);
  void (*DeleteTextures)(int, const unsigned *);
  void (*BindTexture)(unsigned, unsigned);
  void (*TexParameteri)(unsigned, unsigned, int);
  void (*TexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
  void (*GenFramebuffers)(int, unsigned *);
  void (*DeleteFramebuffers)(int, const unsigned *);
  void (*BindFramebuffer)(unsigned, unsigned);
  unsigned (*CheckFramebufferStatus)(unsigned);
  void (*FramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int);
  void (*GenBuffers)(int, unsigned *);
  void (*DeleteBuffers)(int, const unsigned *);
  void (*BufferData)(unsigned, intptr_t, const void *, unsigned);
  void (*GetVertexAttribiv)(unsigned, unsigned, int *);
  void (*GetVertexAttribPointerv)(unsigned, unsigned, void **);
  void (*VertexAttribPointer)(unsigned, int, unsigned, unsigned char, int, const void *);
  void (*EnableVertexAttribArray)(unsigned), (*DisableVertexAttribArray)(unsigned);
  void (*Uniform1f)(int, float);
  void (*Uniform2f)(int, float, float);
} SjStencilGL;

typedef struct {
  int enabled, buffer, size, type, normalized, stride;
  void *pointer;
} SjStencilAttrib;

typedef struct {
  int fn, ref, read_mask, write_mask, fail, zfail, zpass;
} SjStencilFace;

typedef struct {
  int framebuffer, readbuffer, active, texture0, array, scissor[4], viewport[4];
  unsigned char stencil, blend, cull, dither, clip, mask[4];
  float clear[4];
  SjStencilFace faces[2];
  SjStencilAttrib pos;
} SjStencilState;

typedef struct { SjMeshVertex pos; unsigned char index, ref, page, unused; } SjStencilVertex;
static SjStencilGL g_stencil_gl;
static struct {
  SjMeshProgram ids;
  unsigned batch, drawn, capacity, ends[SJ_MESH_ELEMENTS], spans[SJ_MESH_ELEMENTS][3];
  int world_loc, cached;
  LONG linked_generation;
  float bounds[SJ_MESH_ELEMENTS][4];
  float projection[16], view[16];
  int floating;
  unsigned draws;
  LONG generation;
  uintptr_t atlas[SJ_MESH_PAGES];
  SjStencilVertex *raw;
  float world[SJ_MESH_ELEMENTS][16];
  unsigned id_vbo, tri_vbo, tex, fbo, bits;
  unsigned composite, colour_source;
  LONG colour_generation;
  int opacity, pixel_size, projection_loc, view_loc, world_loc_colour, float_loc;
  int width, height, attr, id_attr, step, inv_size, loaded, blit, ready;
  unsigned failures, successes, first_error;
} g_stencil;

/* GLES clamps glStencilFunc's reference to the attachment's bit depth.
** ANGLE may report the unmodified reference until the draw. */
static unsigned sj_stencil_ref(unsigned ref)
{
  return ref < 255 ? ref : 255;
}

static int sj_stencil_error(const char *stage, unsigned err)
{
  if (!g_stencil.failures++ && g_opt_log)
    g_opt_log("StencilTexture fallback: %s (GL %x)", stage, err);
  return 0;
}

static int sj_stencil_load(void)
{
  HMODULE mod;
  const char *ext;
  if (g_stencil.loaded) return 1;
  mod = GetModuleHandleA("libGLESv2.dll");
  if (!mod || !sj_mesh_gl_load()) return 0;
#define SJ_STENCIL_GL(name) do { FARPROC fn_ = GetProcAddress(mod, "gl" #name); \
  if (!fn_) return 0; \
  memcpy(&g_stencil_gl.name, &fn_, sizeof(fn_)); } while (0)
  SJ_STENCIL_GL(GetError); SJ_STENCIL_GL(GetString); SJ_STENCIL_GL(GetShaderInfoLog); SJ_STENCIL_GL(GetProgramInfoLog);
  SJ_STENCIL_GL(GetBooleanv); SJ_STENCIL_GL(GetFloatv); SJ_STENCIL_GL(IsEnabled); SJ_STENCIL_GL(Enable);
  SJ_STENCIL_GL(Disable); SJ_STENCIL_GL(Scissor); SJ_STENCIL_GL(ColorMask); SJ_STENCIL_GL(ClearColor); SJ_STENCIL_GL(Clear);
  SJ_STENCIL_GL(StencilFuncSeparate); SJ_STENCIL_GL(StencilOpSeparate); SJ_STENCIL_GL(StencilMaskSeparate);
  SJ_STENCIL_GL(ActiveTexture); SJ_STENCIL_GL(GenTextures); SJ_STENCIL_GL(DeleteTextures); SJ_STENCIL_GL(BindTexture);
  SJ_STENCIL_GL(TexParameteri); SJ_STENCIL_GL(TexImage2D); SJ_STENCIL_GL(GenFramebuffers); SJ_STENCIL_GL(DeleteFramebuffers);
  SJ_STENCIL_GL(BindFramebuffer); SJ_STENCIL_GL(CheckFramebufferStatus); SJ_STENCIL_GL(FramebufferTexture2D);
  SJ_STENCIL_GL(GenBuffers); SJ_STENCIL_GL(DeleteBuffers); SJ_STENCIL_GL(BufferData); SJ_STENCIL_GL(GetVertexAttribiv);
  SJ_STENCIL_GL(GetVertexAttribPointerv); SJ_STENCIL_GL(VertexAttribPointer); SJ_STENCIL_GL(EnableVertexAttribArray);
  SJ_STENCIL_GL(DisableVertexAttribArray); SJ_STENCIL_GL(Uniform1f); SJ_STENCIL_GL(Uniform2f);
#undef SJ_STENCIL_GL
  ext = (const char *)g_stencil_gl.GetString(0x1f03);
  g_stencil.blit = ext && strstr(ext, "GL_ANGLE_framebuffer_blit");
  return g_stencil.loaded = 1;
}

/* Call before destroying the context, with the stock program active. */
static void sj_stencil_reset(void)
{
  if (!g_stencil.loaded) return;
  sj_mesh_program_reset(&g_stencil.ids);
  if (g_stencil.bits) g_mesh_gl.DeleteProgram(g_stencil.bits);
  if (g_stencil.composite) g_mesh_gl.DeleteProgram(g_stencil.composite);
  if (g_stencil.id_vbo) g_stencil_gl.DeleteBuffers(1, &g_stencil.id_vbo);
  if (g_stencil.tri_vbo) g_stencil_gl.DeleteBuffers(1, &g_stencil.tri_vbo);
  if (g_stencil.fbo) g_stencil_gl.DeleteFramebuffers(1, &g_stencil.fbo);
  if (g_stencil.tex) g_stencil_gl.DeleteTextures(1, &g_stencil.tex);
  free(g_stencil.raw);
  memset(&g_stencil, 0, sizeof(g_stencil));
}

static void sj_stencil_attrib(int attr, SjStencilAttrib *a)
{
  g_stencil_gl.GetVertexAttribiv(attr, 0x8622, &a->enabled);
  g_stencil_gl.GetVertexAttribiv(attr, 0x889f, &a->buffer);
  g_stencil_gl.GetVertexAttribiv(attr, 0x8623, &a->size);
  /* This ANGLE build reports zero for a never-bound, disabled array.
  ** Passing it to VertexAttribPointer raises GL_INVALID_VALUE. Restore
  ** the GLES2 default (four floats, null address) in that case. */
  if (!a->size && !a->enabled && !a->buffer) a->size = 4;
  g_stencil_gl.GetVertexAttribiv(attr, 0x8625, &a->type);
  g_stencil_gl.GetVertexAttribiv(attr, 0x886a, &a->normalized);
  g_stencil_gl.GetVertexAttribiv(attr, 0x8624, &a->stride);
  g_stencil_gl.GetVertexAttribPointerv(attr, 0x8645, &a->pointer);
}

static void sj_stencil_restore_attrib(int attr, const SjStencilAttrib *a, int array)
{
  g_mesh_gl.BindBuffer(0x8892, a->buffer);
  g_stencil_gl.VertexAttribPointer(attr, a->size, a->type, (unsigned char)a->normalized,
                          a->stride, a->pointer);
  if (a->enabled) g_stencil_gl.EnableVertexAttribArray(attr);
  else g_stencil_gl.DisableVertexAttribArray(attr);
  g_mesh_gl.BindBuffer(0x8892, array);
}

static unsigned sj_stencil_program(const char *vs, const char *fs, int attr, int id_attr)
{
  SjMeshGL *gl = &g_mesh_gl;
  unsigned program = gl->CreateProgram();
  char message[512] = {0};
  int i, ok = 0;
  if (!program) return 0;
  for (i = 0; i < 2; ++i) {
    unsigned sh = gl->CreateShader(i ? 0x8b30 : 0x8b31);
    const char *src = i ? fs : vs;
    if (!sh) goto fail;
    gl->ShaderSource(sh, 1, &src, NULL);
    gl->CompileShader(sh);
    gl->GetShaderiv(sh, 0x8b81, &ok);
    if (ok) gl->AttachShader(program, sh);
    else g_stencil_gl.GetShaderInfoLog(sh, sizeof(message), NULL, message);
    gl->DeleteShader(sh);
    if (!ok) goto fail;
  }
  gl->BindAttribLocation(program, attr, "POS2D_UV");
  if (id_attr >= 0) gl->BindAttribLocation(program, id_attr, "sjIdAttrib");
  gl->LinkProgram(program);
  gl->GetProgramiv(program, 0x8b82, &ok);
  if (ok) return program;
  g_stencil_gl.GetProgramInfoLog(program, sizeof(message), NULL, message);
fail:
  if (g_opt_log && !g_stencil.failures) g_opt_log("StencilTexture shader: %s", message);
  gl->DeleteProgram(program);
  return 0;
}


/* Preserve the stock MatrixP * MatrixV order, local-space position,
** and packed UV math. Only the choice of MatrixW and texture unit varies. */
static char *sj_stencil_vertex(const char *src, unsigned batch)
{
  const char *decl = strstr(src, "uniform mat4 MatrixW;");
  const char *start = decl ? strstr(decl, "void main()") : NULL;
  const char *open = start ? strchr(start, '{') : NULL;
  const char *tex = open ? strstr(open, "PS_TEXCOORD = TEXCOORD0;") : NULL;
  char *code;
  int len;
  if (!tex) return NULL;
  ++open;
  tex += strlen("PS_TEXCOORD = TEXCOORD0;");
  code = malloc(strlen(src)+512);
  if (!code) return NULL;
  len = snprintf(code, strlen(src)+512,
    "%.*suniform mat4 sjWorld[%u];\nattribute vec4 sjIdAttrib;\n"
    "varying mediump float sjRef;\n",
    (int)(decl-src), src, batch);
  if (len < 0) { free(code); return NULL; }
  decl += strlen("uniform mat4 MatrixW;");
  strncat(code, decl, open-decl);
  strcat(code, "\nmat4 MatrixW=sjWorld[int(sjIdAttrib.x)];\nsjRef=sjIdAttrib.y;\n");
  strncat(code, open, tex-open);
  strcat(code, "\nPS_TEXCOORD.z+=sjIdAttrib.z;\n");
  strcat(code, tex);
  return code;
}

/* The fragment is checked independently by sj_mesh_stock_world. */
static int sj_stencil_stock_vertex(const char *src)
{
  uint64_t hash = UINT64_C(14695981039346656037);
  size_t j;
  for (j = 0; src[j]; ++j)
    hash = (hash ^ (unsigned char)src[j]) * UINT64_C(1099511628211);
  return j == 4035 && hash == UINT64_C(0x0b88c4ef030ccfdd);
}

static int sj_stencil_link_ids(unsigned stock)
{
  /* This ANGLE version misassigns the extra samplers when an array has
  ** unused trailing slots. Only the first two stock pages are live here. */
  static const char fs[] =
    "precision mediump float;\n"
    "uniform sampler2D SAMPLER[2];\n"
    "uniform sampler2D sjPage2,sjPage3,sjPage4;\n"
    "uniform vec3 FLOAT_PARAMS;\n"
    "varying vec3 PS_POS;\nvarying vec3 PS_TEXCOORD;\nvarying mediump float sjRef;\n"
    "void main(){vec4 colour;\n"
    "if(PS_TEXCOORD.z<0.5) colour=texture2D(SAMPLER[0],PS_TEXCOORD.xy);\n"
    "else if(PS_TEXCOORD.z<1.5) colour=texture2D(SAMPLER[1],PS_TEXCOORD.xy);\n"
    "else if(PS_TEXCOORD.z<2.5) colour=texture2D(sjPage2,PS_TEXCOORD.xy);\n"
    "else if(PS_TEXCOORD.z<3.5) colour=texture2D(sjPage3,PS_TEXCOORD.xy);\n"
    "else colour=texture2D(sjPage4,PS_TEXCOORD.xy);\n"
    "if(FLOAT_PARAMS.y>0.0 && PS_POS.y<FLOAT_PARAMS.x) discard;\n"
    "if(colour.a<1.0) discard;\n"
    "gl_FragColor=vec4(sjRef/255.0,0.,0.,1.);}\n";
  static const char *const names[] = {"MatrixP","MatrixV","FLOAT_PARAMS","TIMEPARAMS"};
  static const char *const samplers[] = {"SAMPLER[0]","SAMPLER[1]","sjPage2","sjPage3","sjPage4"};
  static const int units[] = {0,1,5,6,7};
  SjMeshGL *gl = &g_mesh_gl;
  unsigned vs = 0, p = 0;
  int i, len = 0, vectors = 0;
  char *src = NULL, *vertex = NULL, *raw = NULL;
  if (g_stencil.ids.source == stock && g_stencil.linked_generation == g_mesh.checked_generation)
    return g_stencil.ids.program != 0;
  g_stencil.linked_generation = g_mesh.checked_generation;
  g_stencil.cached = 0;
  sj_mesh_program_reset(&g_stencil.ids);
  g_stencil.ids.source = stock;
  gl->GetIntegerv(0x8dfb, &vectors); /* MAX_VERTEX_UNIFORM_VECTORS */
  if (vectors < 80) return 0;
  g_stencil.batch = vectors >= 208 ? 48 : (unsigned)(vectors-16)/4;
  raw = sj_mesh_read_fragment(stock, &vs);
  if (!raw || !vs) goto done;
  gl->GetShaderiv(vs, 0x8b88, &len);
  if (len <= 1 || len > 65536 || !(src = calloc(1, len))) goto done;
  gl->GetShaderSource(vs, len, NULL, src);
  if (!sj_stencil_stock_vertex(src)) goto done;
  vertex = sj_stencil_vertex(src, g_stencil.batch);
  if (!vertex) goto done;
  g_stencil.id_attr = 7;
  p = sj_stencil_program(vertex, fs, 6, g_stencil.id_attr);
  if (!p || gl->GetAttribLocation(p, "POS2D_UV") != 6 ||
      gl->GetAttribLocation(p, "sjIdAttrib") != g_stencil.id_attr) goto done;
  g_stencil.world_loc = gl->GetUniformLocation(p, "sjWorld[0]");
  if (g_stencil.world_loc < 0) goto done;
  for (i = 0; i < 4; ++i) {
    int from = gl->GetUniformLocation(stock, names[i]);
    int to = gl->GetUniformLocation(p, names[i]);
    if (from < 0 || to < 0) goto done;
    g_stencil.ids.uniforms[i].from = from;
    g_stencil.ids.uniforms[i].to = to;
    g_stencil.ids.uniforms[i].type = i < 2 ? 0x8b5c : i == 2 ? 0x8b51 : 0x8b52;
  }
  g_stencil.ids.count = 4;
  gl->UseProgram(p);
  for (i = 0; i < 5; ++i) {
    int loc = gl->GetUniformLocation(p, samplers[i]);
    if (loc < 0) break;
    gl->Uniform1i(loc, units[i]);
  }
  gl->UseProgram(stock);
  if (i == 5) { g_stencil.ids.program = p; p = 0; }
done:
  if (p) gl->DeleteProgram(p);
  free(raw); free(src); free(vertex);
  return g_stencil.ids.program != 0;
}

static void sj_stencil_save(SjStencilState *s, int attr)
{
  int i;
  SjMeshGL *gl = &g_mesh_gl;
  gl->GetIntegerv(0x8ca6, &s->framebuffer);
  if (g_stencil.blit) gl->GetIntegerv(0x8caa, &s->readbuffer);
  gl->GetIntegerv(0x84e0, &s->active);
  gl->GetIntegerv(0x8894, &s->array);
  gl->GetIntegerv(0x0c10, s->scissor);
  gl->GetIntegerv(0x0ba2, s->viewport);
  g_stencil_gl.GetBooleanv(0x0c23, s->mask);
  g_stencil_gl.GetFloatv(0x0c22, s->clear);
  s->stencil = g_stencil_gl.IsEnabled(0x0b90);
  s->blend = g_stencil_gl.IsEnabled(0x0be2);
  s->cull = g_stencil_gl.IsEnabled(0x0b44);
  s->dither = g_stencil_gl.IsEnabled(0x0bd0);
  s->clip = g_stencil_gl.IsEnabled(0x0c11);
  for (i = 0; i < 2; ++i) {
    SjStencilFace *f = &s->faces[i];
    gl->GetIntegerv(i ? 0x8800 : 0x0b92, &f->fn);
    gl->GetIntegerv(i ? 0x8ca3 : 0x0b97, &f->ref);
    gl->GetIntegerv(i ? 0x8ca4 : 0x0b93, &f->read_mask);
    gl->GetIntegerv(i ? 0x8ca5 : 0x0b98, &f->write_mask);
    gl->GetIntegerv(i ? 0x8801 : 0x0b94, &f->fail);
    gl->GetIntegerv(i ? 0x8802 : 0x0b95, &f->zfail);
    gl->GetIntegerv(i ? 0x8803 : 0x0b96, &f->zpass);
  }
  sj_stencil_attrib(attr, &s->pos);
  g_stencil_gl.ActiveTexture(0x84c0);
  gl->GetIntegerv(0x8069, &s->texture0);
  g_stencil_gl.ActiveTexture(s->active);
}

static void sj_stencil_bind_dest(const SjStencilState *s)
{
  g_stencil_gl.BindFramebuffer(0x8d40, s->framebuffer);
  if (g_stencil.blit && s->readbuffer != s->framebuffer)
    g_stencil_gl.BindFramebuffer(0x8ca8, s->readbuffer);
}

static void sj_stencil_restore(const SjStencilState *s, unsigned program, int attr)
{
  int i;
  sj_stencil_bind_dest(s);
  g_stencil_gl.ActiveTexture(0x84c0);
  g_stencil_gl.BindTexture(0x0de1, s->texture0);
  g_stencil_gl.ActiveTexture(s->active);
  sj_stencil_restore_attrib(attr, &s->pos, s->array);
  g_mesh_gl.UseProgram(program);
  for (i = 0; i < 2; ++i) {
    unsigned face = i ? 0x405 : 0x404;
    const SjStencilFace *f = &s->faces[i];
    g_stencil_gl.StencilFuncSeparate(face, f->fn, f->ref, f->read_mask);
    g_stencil_gl.StencilOpSeparate(face, f->fail, f->zfail, f->zpass);
    g_stencil_gl.StencilMaskSeparate(face, f->write_mask);
  }
  g_stencil_gl.ColorMask(s->mask[0], s->mask[1], s->mask[2], s->mask[3]);
  g_stencil_gl.ClearColor(s->clear[0], s->clear[1], s->clear[2], s->clear[3]);
  g_stencil_gl.Scissor(s->scissor[0], s->scissor[1], s->scissor[2], s->scissor[3]);
  (s->stencil ? g_stencil_gl.Enable : g_stencil_gl.Disable)(0x0b90);
  (s->blend ? g_stencil_gl.Enable : g_stencil_gl.Disable)(0x0be2);
  (s->cull ? g_stencil_gl.Enable : g_stencil_gl.Disable)(0x0b44);
  (s->dither ? g_stencil_gl.Enable : g_stencil_gl.Disable)(0x0bd0);
  (s->clip ? g_stencil_gl.Enable : g_stencil_gl.Disable)(0x0c11);
}

/* Clip both the offscreen clear and every resolve to the same rectangle. */
static int sj_stencil_intersect(int *r, const int *b)
{
  int i;
  for (i = 0; i < 2; ++i) {
    int64_t end = (int64_t)b[i]+b[i+2];
    int last = r[i]+r[i+2];
    if (r[i] < b[i]) r[i] = b[i];
    if (end <= r[i] || last <= r[i]) return 0;
    r[i+2] = (end < last ? (int)end : last)-r[i];
  }
  return 1;
}

static int sj_stencil_programs(int attr)
{
  static const char vs[] =
    "attribute vec2 POS2D_UV;\n"
    "void main(){gl_Position=vec4(POS2D_UV,0.0,1.0);}\n";
  static const char fs[] =
    "precision highp float;\n"
    "uniform sampler2D sjIds;\nuniform vec2 sjInv;\nuniform float sjStep;\n"
    "void main(){vec4 value=texture2D(sjIds,gl_FragCoord.xy*sjInv);"
    "float id=floor(value.r*255.0+0.5);"
    "if(value.a<0.5 || (sjStep>0.0 && mod(floor(id*sjStep),2.0)<0.5)) discard;"
    "gl_FragColor=vec4(0.0);}\n";
  if (!g_stencil.bits || g_stencil.attr != attr) {
    if (g_stencil.bits) g_mesh_gl.DeleteProgram(g_stencil.bits);
    g_stencil.ready = 0;
    g_stencil.attr = attr;
    g_stencil.bits = sj_stencil_program(vs, fs, attr, -1);
    if (!g_stencil.bits) return 0;
    g_stencil.step = g_mesh_gl.GetUniformLocation(g_stencil.bits, "sjStep");
    g_stencil.inv_size = g_mesh_gl.GetUniformLocation(g_stencil.bits, "sjInv");
  }
  if (g_stencil.step < 0 || g_stencil.inv_size < 0) return 0;
  return 1;
}

/* Both passes reuse one texture and a single fullscreen triangle. */
static int sj_stencil_target(int w, int h)
{
  static const float triangle[6] = {-1,-1, 3,-1, -1,3};
  if (!g_stencil.tri_vbo) {
    g_stencil_gl.GenBuffers(1, &g_stencil.tri_vbo);
    if (!g_stencil.tri_vbo) return 0;
    g_mesh_gl.BindBuffer(0x8892, g_stencil.tri_vbo);
    g_stencil_gl.BufferData(0x8892, sizeof(triangle), triangle, 0x88e4);
    if (g_stencil_gl.GetError()) {
      g_stencil_gl.DeleteBuffers(1, &g_stencil.tri_vbo);
      g_stencil.tri_vbo = 0;
      return 0;
    }
  }
  if (!g_stencil.tex) g_stencil_gl.GenTextures(1, &g_stencil.tex);
  if (!g_stencil.fbo) g_stencil_gl.GenFramebuffers(1, &g_stencil.fbo);
  if (!g_stencil.tex || !g_stencil.fbo) return 0;
  g_stencil_gl.BindFramebuffer(0x8d40, g_stencil.fbo);
  if (g_stencil_gl.GetError()) return 0;
  if (w != g_stencil.width || h != g_stencil.height) {
    g_stencil.width = g_stencil.height = g_stencil.ready = 0;
    g_stencil_gl.BindTexture(0x0de1, g_stencil.tex);
    g_stencil_gl.TexParameteri(0x0de1, 0x2800, 0x2600);
    g_stencil_gl.TexParameteri(0x0de1, 0x2801, 0x2600);
    g_stencil_gl.TexParameteri(0x0de1, 0x2802, 0x812f);
    g_stencil_gl.TexParameteri(0x0de1, 0x2803, 0x812f);
    g_stencil_gl.TexImage2D(0x0de1, 0, 0x1908, w, h, 0, 0x1908, 0x1401, NULL);
    g_stencil_gl.FramebufferTexture2D(0x8d40, 0x8ce0, 0x0de1, g_stencil.tex, 0);
    if (g_stencil_gl.GetError()) return 0;
    g_stencil.width = w;
    g_stencil.height = h;
    g_stencil.ready = 0;
  }
  return g_stencil_gl.CheckFramebufferStatus(0x8d40) == 0x8cd5;
}

/* Compute a conservative scissor in GL window coordinates. The matrices
** are already transposed for GLES. With positive homogeneous W the extrema
** are at the corners. Keep the entire viewport at the near plane or with
** time-dependent displacement. Pad for shader and rasterisation rounding. */
static int sj_mesh_project_bounds(int *box, const float bounds[][4],
                                  const float world[][16], uint32_t count,
                                  const float *view, const float *projection)
{
  float pv[16], m[16], lo[2] = {1, 1}, hi[2] = {-1, -1};
  unsigned i, j, k;
  sj_mat4_mul_win64(pv, view, projection);
  for (i = 0; i < count; ++i) {
    const float *b = bounds[i];
    sj_mat4_mul_win64(m, world[i], pv);
    for (j = 0; j < 4; ++j) {
      float x = b[(j & 1)*2], y = b[(j & 2)+1];
      float w = m[3]*x + m[7]*y + m[15];
      if (!isfinite(w) || w <= .01f) return 1;
      for (k = 0; k < 2; ++k) {
        float u = (m[k]*x + m[4+k]*y + m[12+k])/w;
        if (!isfinite(u)) return 1;
        if (u < lo[k]) lo[k] = u;
        if (u > hi[k]) hi[k] = u;
      }
    }
  }
  for (k = 0; k < 2; ++k) {
    float scale = .5f * box[k+2];
    int a = lo[k] <= -1.f ? 0 : (int)((lo[k]+1.f)*scale)-4;
    int b = hi[k] >= 1.f ? box[k+2] : (int)((hi[k]+1.f)*scale)+5;
    if (a < 0) a = 0;
    if (b > box[k+2]) b = box[k+2];
    box[k] += a;
    box[k+2] = b-a;
  }
  return box[2] > 0 && box[3] > 0;
}

static int sj_stencil_bounds(int *box)
{
  return g_stencil.floating ||
         sj_mesh_project_bounds(box, g_stencil.bounds, g_stencil.world, g_stencil.drawn,
                                g_stencil.view, g_stencil.projection);
}

/* Pass an active program writing vec4(reference/255,0,0,1) on surviving
** fragments. Resolve only inside the projected bounds and DST scissor.
** A zero return requests the stock ALWAYS/REPLACE pass. */
static int sj_stencil_resolve(unsigned program)
{
  SjMeshGL *gl = &g_mesh_gl;
  SjStencilState s = {0};
  int box[4], attr, bits = 0, samples = 0, current = 0, i, w, h;
  const char *stage;
  unsigned error = 0;
  if (!program || !g_stencil.batch || !g_stencil.drawn || !sj_stencil_load()) return 0;
  attr = gl->GetAttribLocation(program, "POS2D_UV");
  gl->GetIntegerv(0x8b8d, &current);
  gl->GetIntegerv(0x0d57, &bits);
  gl->GetIntegerv(0x80a8, &samples);
  if (attr < 0 || current != (int)program || bits != 8 || samples ||
      g_stencil_gl.IsEnabled(0x0b71) || g_stencil_gl.IsEnabled(0x809e) || g_stencil_gl.IsEnabled(0x80a0))
    return sj_stencil_error("target/depth/MSAA", g_stencil_gl.GetError());
  sj_stencil_save(&s, attr);
  error = g_stencil_gl.GetError();
  if (error || !s.pos.enabled || !s.pos.buffer || !s.stencil ||
      s.mask[0] || s.mask[1] || s.mask[2] || s.mask[3])
    return sj_stencil_error("state/colour mask", error);
  for (i = 0; i < 2; ++i) {
    const SjStencilFace *f = &s.faces[i];
    if (f->fn != 0x207 || f->zpass != 0x1e01 || (f->write_mask & 255) != 255)
      return sj_stencil_error("expected ALWAYS/REPLACE", 0);
  }
  memcpy(box, s.viewport, sizeof(box));
  if (box[0] < 0 || box[1] < 0 || box[2] <= 0 || box[3] <= 0 ||
      box[0] > 8192-box[2] || box[1] > 8192-box[3]) return 0;
  w = box[0]+box[2]; h = box[1]+box[3];
  if ((int64_t)w*h > 4096*2160 || !sj_stencil_bounds(box) ||
      (s.clip && !sj_stencil_intersect(box, s.scissor))) return 0;
  g_stencil.draws = 0;
  stage = "offscreen resources";
  g_stencil_gl.ActiveTexture(0x84c0);
  if (!sj_stencil_programs(attr) || !sj_stencil_target(w, h)) goto failed;
  g_stencil_gl.BindTexture(0x0de1, s.texture0);
  g_stencil_gl.Disable(0x0b90); /* stencil */
  g_stencil_gl.Disable(0x0be2); /* blend */
  g_stencil_gl.Disable(0x0bd0); /* dither */
  g_stencil_gl.Enable(0x0c11);
  g_stencil_gl.Scissor(box[0], box[1], box[2], box[3]);
  g_stencil_gl.ColorMask(1,1,1,1);
  g_stencil_gl.ClearColor(0,0,0,0);
  g_stencil_gl.Clear(0x4000);
  {
    unsigned base = 0, start = 0;
    while (base < g_stencil.drawn) {
      unsigned n = g_stencil.drawn-base;
      unsigned end;
      if (n > g_stencil.batch) n = g_stencil.batch;
      end = g_stencil.ends[base+n-1];
      gl->UniformMatrix4fv(g_stencil.world_loc, n, 0, g_stencil.world[base]);
      gl->DrawArrays(4, start, end-start);
      ++g_stencil.draws;
      start = end;
      base += n;
    }
  }
  stage = "ID pass";
  if ((error = g_stencil_gl.GetError()) != 0) goto failed;

  sj_stencil_bind_dest(&s);
  g_stencil_gl.ColorMask(0,0,0,0);
  g_stencil_gl.Disable(0x0b44); /* cull */
  g_stencil_gl.Enable(0x0b90);
  g_stencil_gl.BindTexture(0x0de1, g_stencil.tex);
  gl->UseProgram(g_stencil.bits);
  gl->BindBuffer(0x8892, g_stencil.tri_vbo);
  g_stencil_gl.VertexAttribPointer(attr, 2, 0x1406, 0, 0, NULL);
  g_stencil_gl.Uniform2f(g_stencil.inv_size, 1.f/w, 1.f/h);
  g_stencil_gl.Uniform1f(g_stencil.step, 0.f);
  /* FRONT_AND_BACK is essential on ANGLE. A write-masked dry run
  ** validates the resolve pipeline before the first real write. */
  g_stencil_gl.StencilFuncSeparate(0x408, 0x207, 0, 255);
  g_stencil_gl.StencilOpSeparate(0x408, 0x1e00, 0x1e00, 0x1e01);
  g_stencil_gl.StencilMaskSeparate(0x408, 0);
  stage = "resolve setup";
  if ((error = g_stencil_gl.GetError()) != 0) goto failed;
  if (!g_stencil.ready) {
    gl->DrawArrays(4, 0, 3);
    stage = "resolve dry run";
    if ((error = g_stencil_gl.GetError()) != 0) goto failed;
    g_stencil.ready = 1;
    ++g_stencil.draws;
  }
  /* Start at zero only where the mesh survived the original alpha
  ** test. Every other pixel must retain its pre-existing stencil. */
  g_stencil_gl.StencilMaskSeparate(0x408, 255);
  gl->DrawArrays(4, 0, 3);
  g_stencil_gl.StencilFuncSeparate(0x408, 0x207, 255, 255);
  ++g_stencil.draws;
  /* The clear above already wrote the unused high bits as zero. */
  for (i = 1; (unsigned)i <= sj_stencil_ref(g_stencil.drawn+1); i *= 2) {
    ++g_stencil.draws;
    g_stencil_gl.Uniform1f(g_stencil.step, 1.f/i);
    g_stencil_gl.StencilMaskSeparate(0x408, i);
    gl->DrawArrays(4, 0, 3);
  }
  error = g_stencil_gl.GetError();
  sj_stencil_restore(&s, program, attr);
  unsigned restore_error = g_stencil_gl.GetError();
  if (error || restore_error) {
    /* A partial resolve can be overwritten by the native ALWAYS/REPLACE
    ** pass over the same geometry. Disable further attempts this session. */
    g_stencil.first_error = error ? error : restore_error;
    return sj_stencil_error(error ? "commit" : "restore", g_stencil.first_error);
  }
  if (!g_stencil.successes++ && g_opt_log)
    g_opt_log("StencilTexture active: %dx%d RGBA8, %u per batch, up to 9 resolve draws", w, h, g_stencil.batch);
  return 1;
failed:
  sj_stencil_restore(&s, program, attr);
  return sj_stencil_error(stage, error ? error : g_stencil_gl.GetError());
}


/* Build a raw stream for the current animation frame. Retain it between
** copies of the same frame, keyed on every span and Build. */
static int sj_stencil_vbo(const SjMeshEntry *e)
{
  SjMeshSource *src[SJ_MESH_PAGES] = {0};
  uint32_t start = 0, i, j, size = 0;
  int ok = 0, same;
  same = g_stencil.cached && g_stencil.generation == e->key.generation &&
         g_stencil.drawn == e->drawn && !memcmp(g_stencil.atlas, e->atlas, sizeof(e->atlas));
  for (i = 0; i < e->drawn; ++i) {
    const SjStencilElement *c = e->stencil+i;
    if (!c->n || c->n%3 || c->n > SJ_MESH_INPUT_VERTICES-size ||
        c->slot >= e->pages || !e->span[c->slot]) return 0;
    size += c->n;
    if (same && (g_stencil.spans[i][0] != c->first || g_stencil.spans[i][1] != c->n ||
                 g_stencil.spans[i][2] != c->slot)) same = 0;
  }
  if (e->key.generation != InterlockedCompareExchange(&g_mesh_generation, 0, 0)) return 0;
  if (same) return 1;
  g_stencil.cached = 0;
  if (size > g_stencil.capacity) {
    SjStencilVertex *larger = realloc(g_stencil.raw, size*sizeof(*larger));
    if (!larger) return 0;
    g_stencil.raw = larger;
    g_stencil.capacity = size;
  }
  AcquireSRWLockExclusive(&g_source_lock);
  for (i = 0; i < e->pages; ++i) {
    SjMeshSource *s;
    if (!e->span[i]) continue;
    s = *sj_source_find(e->atlas[i]);
    if (s && s->manager == (uintptr_t)g_mesh.manager &&
        s->id == sj_mesh_u32((const void *)e->atlas[i], 0x80)) {
      src[i] = s;
      ++s->refs;
    }
  }
  ReleaseSRWLockExclusive(&g_source_lock);
  for (i = 0; i < e->drawn; ++i) {
    const SjStencilElement *c = e->stencil+i;
    const SjMeshSource *s = src[c->slot];
    SjStencilVertex *dst = g_stencil.raw+start;
    if (!s || c->first > s->count || c->n > s->count-c->first) goto done;
    g_stencil.spans[i][0] = c->first;
    g_stencil.spans[i][1] = c->n;
    g_stencil.spans[i][2] = c->slot;
    if (s->compact) {
      const SjMeshVertex *p = s->vertices+c->first/3;
      if (c->first%6 || c->n%6) goto done;
      for (j = 0; j < c->n; j += 6, p += 2) {
        SjMeshVertex q[6];
        unsigned k;
        sj_mesh_expand(q, p[0], p[1]);
        for (k = 0; k < 6; ++k) dst[j+k].pos = q[k];
      }
    } else {
      for (j = 0; j < c->n; ++j) dst[j].pos = s->vertices[c->first+j];
    }
    float *bounds = g_stencil.bounds[i];
    bounds[0] = bounds[2] = dst[0].pos.x;
    bounds[1] = bounds[3] = dst[0].pos.y;
    for (j = 0; j < c->n; ++j) {
      const float x = dst[j].pos.x, y = dst[j].pos.y;
      if (!isfinite(x) || !isfinite(y)) goto done;
      if (x < bounds[0]) bounds[0] = x;
      if (x > bounds[2]) bounds[2] = x;
      if (y < bounds[1]) bounds[1] = y;
      if (y > bounds[3]) bounds[3] = y;
      dst[j].index = (unsigned char)(i%g_stencil.batch);
      dst[j].ref = (unsigned char)sj_stencil_ref(i+2);
      dst[j].page = (unsigned char)c->slot;
      dst[j].unused = 0;
    }
    start += c->n;
    g_stencil.ends[i] = start;
  }
  ok = 1;
done:
  AcquireSRWLockExclusive(&g_source_lock);
  for (i = 0; i < e->pages; ++i) if (src[i]) sj_source_drop(src[i]);
  ReleaseSRWLockExclusive(&g_source_lock);
  if (!ok || e->key.generation != InterlockedCompareExchange(&g_mesh_generation, 0, 0)) return 0;
  g_stencil_gl.BufferData(0x8892, size*sizeof(*g_stencil.raw), g_stencil.raw, 0x88e0);
  if (g_stencil_gl.GetError()) return 0;
  memcpy(g_stencil.atlas, e->atlas, sizeof(e->atlas));
  g_stencil.generation = e->key.generation;
  g_stencil.drawn = e->drawn;
  return g_stencil.cached = 1;
}

static unsigned sj_stencil_ids(const SjMeshEntry *e, unsigned stock, const float *world)
{
  SjMeshGL *gl = &g_mesh_gl;
  SjMeshProgram *v = &g_stencil.ids;
  SjStencilAttrib pos = {0}, previous = {0};
  unsigned i, j, k, err;
  int current = 0, array = 0, ok = 0;
  if (!e || !stock || !world || !e->stencil || !e->drawn || e->drawn > SJ_MESH_ELEMENTS ||
      e->drawn > e->key.count || e->key.siblings || !e->pages ||
      e->pages > SJ_MESH_PAGES || g_stencil.first_error || !sj_stencil_load()) return 0;
  err = g_stencil_gl.GetError();
  if (err) return sj_stencil_error("pre-existing GL error", err);
  gl->GetIntegerv(0x8b8d, &current);
  if ((unsigned)current != stock) return sj_stencil_error("stock not current", 0);
  if (!sj_stencil_link_ids(stock)) return sj_stencil_error("ID link", g_stencil_gl.GetError());
  sj_stencil_attrib(6, &pos);
  sj_stencil_attrib(7, &previous);
  if (pos.size < 1 || pos.size > 4 || previous.size < 1 || previous.size > 4) return 0;
  gl->GetIntegerv(0x8894, &array);
  if (!g_stencil.id_vbo) g_stencil_gl.GenBuffers(1, &g_stencil.id_vbo);
  err = g_stencil_gl.GetError();
  if (!g_stencil.id_vbo || err) return sj_stencil_error("ID attrib", err);
  gl->BindBuffer(0x8892, g_stencil.id_vbo);
  if (g_stencil_gl.GetError() || !sj_stencil_vbo(e)) {
    gl->BindBuffer(0x8892, array);
    return sj_stencil_error("source geometry", g_stencil_gl.GetError());
  }
  for (i = 0; i < e->drawn; ++i) {
    float m[16];
    sj_mat4_mul_win64(m, world, e->stencil[i].m);
    for (j = 0; j < 4; ++j)
      for (k = 0; k < 4; ++k) g_stencil.world[i][4*j+k] = m[4*k+j];
  }
  g_stencil_gl.VertexAttribPointer(6, 4, 0x1406, 0, sizeof(SjStencilVertex), NULL);
  g_stencil_gl.VertexAttribPointer(7, 4, 0x1401, 0, sizeof(SjStencilVertex),
                             (void *)(uintptr_t)offsetof(SjStencilVertex,index));
  g_stencil_gl.EnableVertexAttribArray(6);
  g_stencil_gl.EnableVertexAttribArray(7);
  gl->UseProgram(v->program);
  for (i = 0; i < v->count; ++i) {
    float data[16];
    int loc = v->uniforms[i].to;
    gl->GetUniformfv(stock, v->uniforms[i].from, data);
    if (i == 0) memcpy(g_stencil.projection, data, sizeof(data));
    if (i == 1) memcpy(g_stencil.view, data, sizeof(data));
    if (i == 2) g_stencil.floating = data[2] > 0.f;
    switch (v->uniforms[i].type) {
    case 0x8b51: gl->Uniform3fv(loc, 1, data); break;
    case 0x8b52: gl->Uniform4fv(loc, 1, data); break;
    case 0x8b5c: gl->UniformMatrix4fv(loc, 1, 0, data); break;
    }
  }
  err = g_stencil_gl.GetError();
  if (err) sj_stencil_error("ID inputs", err);
  else ok = sj_stencil_resolve(v->program);
  gl->UseProgram(stock);
  sj_stencil_restore_attrib(7, &previous, array);
  sj_stencil_restore_attrib(6, &pos, array);
  err = g_stencil_gl.GetError();
  if (err) {
    g_stencil.first_error = err;
    sj_stencil_error("attribute restore", err);
  }
  return ok && !err ? g_stencil.draws : 0;
}
/* Combine the original premultiplied colours at full opacity, then scale
** RGB and alpha together. Do not apply alpha per symbol a second time. */
static int sj_composite_program(unsigned stock)
{
  static const char vs[] =
    "attribute vec2 POS2D_UV;\n"
    "void main(){gl_Position=vec4(POS2D_UV,0.,1.);}\n";
  static const char fs[] =
    "precision highp float;\n"
    "uniform sampler2D sjColour;\nuniform vec2 sjPixel;\nuniform float sjOpacity;\n"
    "void main(){gl_FragColor=texture2D(sjColour,gl_FragCoord.xy*sjPixel)*sjOpacity;}\n";
  SjMeshGL *gl = &g_mesh_gl;
  if (g_stencil.colour_source != stock || g_stencil.colour_generation != g_mesh.checked_generation) {
    unsigned vs_id;
    int len = 0, valid;
    char *fragment = sj_mesh_read_fragment(stock, &vs_id), *src;
    if (!fragment) return 0;
    free(fragment);
    gl->GetShaderiv(vs_id, 0x8b88, &len);
    if (len != 4036 || !(src = calloc(1, len))) return 0;
    gl->GetShaderSource(vs_id, len, NULL, src);
    valid = sj_stencil_stock_vertex(src);
    free(src);
    if (!valid) return 0;
    g_stencil.projection_loc = gl->GetUniformLocation(stock, "MatrixP");
    g_stencil.view_loc = gl->GetUniformLocation(stock, "MatrixV");
    g_stencil.world_loc_colour = gl->GetUniformLocation(stock, "MatrixW");
    g_stencil.float_loc = gl->GetUniformLocation(stock, "FLOAT_PARAMS");
    if (g_stencil.projection_loc < 0 || g_stencil.view_loc < 0 ||
        g_stencil.world_loc_colour < 0 || g_stencil.float_loc < 0) return 0;
    g_stencil.colour_source = stock;
    g_stencil.colour_generation = g_mesh.checked_generation;
  }
  if (!g_stencil.composite) {
    g_stencil.composite = sj_stencil_program(vs, fs, 6, -1);
    if (!g_stencil.composite) return 0;
    /* A newly linked sampler defaults to unit zero. */
    g_stencil.opacity = gl->GetUniformLocation(g_stencil.composite, "sjOpacity");
    g_stencil.pixel_size = gl->GetUniformLocation(g_stencil.composite, "sjPixel");
  }
  return g_stencil.opacity >= 0 && g_stencil.pixel_size >= 0;
}

static int sj_composite_blend(void)
{
  static const unsigned state[] = {0x80c9, 0x80c8, 0x80cb, 0x80ca, 0x8009, 0x883d};
  static const int expected[] = {1, 0x303, 1, 0x303, 0x8006, 0x8006};
  for (unsigned i = 0; i < sizeof(state)/sizeof(state[0]); ++i) {
    int value = 0;
    g_mesh_gl.GetIntegerv(state[i], &value);
    if (value != expected[i]) return 0;
  }
  return 1;
}

static int sj_composite_draw(const SjMeshEntry *e, const SjMeshProgram *wide, float opacity)
{
  SjMeshGL *gl = &g_mesh_gl;
  SjStencilState s = {0};
  unsigned stock = g_mesh.checked_program, error;
  int current = 0, samples = 0, bits = 0, box[4], w, h, committed = 0;
  float pv[16], view[16], world[1][16], floating[4];
  if (!sj_stencil_load()) return 0;
  gl->GetIntegerv(0x8b8d, &current);
  gl->GetIntegerv(0x80a8, &samples);
  gl->GetIntegerv(0x0d57, &bits);
  if ((unsigned)current != stock || bits != 8 || samples || g_stencil_gl.IsEnabled(0x0b71) ||
      g_stencil_gl.IsEnabled(0x809e) || g_stencil_gl.IsEnabled(0x80a0) ||
      !sj_composite_blend() || !sj_composite_program(stock)) return 0;
  sj_stencil_save(&s, 6);
  if (!s.blend || !s.mask[0] || !s.mask[1] || !s.mask[2] || !s.mask[3] ||
      s.pos.size < 1 || s.pos.size > 4 || (g_stencil.fbo && s.framebuffer == (int)g_stencil.fbo) ||
      (g_stencil.tex && s.texture0 == (int)g_stencil.tex) || !s.stencil)
    return 0;
  for (unsigned i = 0; i < 2; ++i) {
    const SjStencilFace *face = &s.faces[i];
    if (face->fn != 0x206 || (face->read_mask & 255) != 255 || face->ref < 0 ||
        sj_stencil_ref((unsigned)face->ref) != sj_stencil_ref(e->drawn+1) ||
        face->fail != 0x1e00 || face->zfail != 0x1e00 || face->zpass != 0x1e00) return 0;
  }
  memcpy(box, s.viewport, sizeof(box));
  if (box[0] < 0 || box[1] < 0 || box[2] <= 0 || box[3] <= 0 ||
      box[0] > 8192-box[2] || box[1] > 8192-box[3]) return 0;
  w = box[0]+box[2]; h = box[1]+box[3];
  if ((int64_t)w*h > 4096*2160) return 0;
  gl->GetUniformfv(stock, g_stencil.projection_loc, pv);
  gl->GetUniformfv(stock, g_stencil.view_loc, view);
  gl->GetUniformfv(stock, g_stencil.world_loc_colour, world[0]);
  gl->GetUniformfv(stock, g_stencil.float_loc, floating);
  if (g_stencil_gl.GetError() ||
      (floating[2] <= 0.f && !sj_mesh_project_bounds(box, &e->bounds, world, 1, view, pv)) ||
      (s.clip && !sj_stencil_intersect(box, s.scissor))) return 0;
  g_stencil_gl.ActiveTexture(0x84c0);
  if (!sj_stencil_target(w, h)) goto restore;
  g_stencil_gl.BindTexture(0x0de1, s.texture0);
  g_stencil_gl.Disable(0x0b90); /* No per-element stencil test inside the group. */
  g_stencil_gl.Disable(0x0bd0);
  g_stencil_gl.Enable(0x0c11);
  g_stencil_gl.Scissor(box[0], box[1], box[2], box[3]);
  g_stencil_gl.ClearColor(0,0,0,0);
  g_stencil_gl.Clear(0x4000);
  if (wide) sj_mesh_use_wide(wide);
  gl->DrawArrays(4, 0, e->vertices);
  if (g_stencil_gl.GetError()) goto restore;

  sj_stencil_bind_dest(&s);
  g_stencil_gl.BindTexture(0x0de1, g_stencil.tex);
  /* Preserve rejection by higher pre-existing stencil references. */
  g_stencil_gl.Enable(0x0b90);
  g_stencil_gl.Disable(0x0b44);
  gl->UseProgram(g_stencil.composite);
  gl->BindBuffer(0x8892, g_stencil.tri_vbo);
  g_stencil_gl.VertexAttribPointer(6, 2, 0x1406, 0, 0, NULL);
  g_stencil_gl.EnableVertexAttribArray(6);
  g_stencil_gl.Uniform2f(g_stencil.pixel_size, 1.f/w, 1.f/h);
  g_stencil_gl.Uniform1f(g_stencil.opacity, opacity);
  if (g_stencil_gl.GetError()) goto restore;
  gl->DrawArrays(4, 0, 3);
  committed = !g_stencil_gl.GetError();
restore:
  sj_stencil_restore(&s, stock, 6);
  error = g_stencil_gl.GetError();
  if (error) {
    g_stencil.first_error = error;
    sj_stencil_error("composite restore", error);
  }
  /* Never replay a blended draw after the destination was updated. */
  return committed;
}

#endif
