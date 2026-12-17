/*
** Optional GLES2 variant for 3-5 animation pages, Win64 Build 765779.
** Keep the linked DST programs intact. Reuse the live vertex shader and
** specialise only the atlas selection in a private fragment shader.
*/
#ifndef SJ_ANIM_MESH_GL_WIN64_H
#define SJ_ANIM_MESH_GL_WIN64_H

typedef struct {
  void (*GetIntegerv)(unsigned, int *);
  void (*GetProgramiv)(unsigned, unsigned, int *);
  void (*GetAttachedShaders)(unsigned, int, int *, unsigned *);
  void (*GetShaderiv)(unsigned, unsigned, int *);
  void (*GetShaderSource)(unsigned, int, int *, char *);
  unsigned (*CreateShader)(unsigned);
  void (*ShaderSource)(unsigned, int, const char *const *, const int *);
  void (*CompileShader)(unsigned);
  void (*DeleteShader)(unsigned);
  unsigned (*CreateProgram)(void);
  void (*AttachShader)(unsigned, unsigned);
  void (*BindAttribLocation)(unsigned, unsigned, const char *);
  int (*GetAttribLocation)(unsigned, const char *);
  void (*LinkProgram)(unsigned);
  void (*DeleteProgram)(unsigned);
  void (*UseProgram)(unsigned);
  void (*GetActiveUniform)(unsigned, unsigned, int, int *, int *, unsigned *, char *);
  int (*GetUniformLocation)(unsigned, const char *);
  void (*GetUniformfv)(unsigned, int, float *);
  void (*Uniform1i)(int, int);
  gl_uniform_fv_fn Uniform3fv, Uniform4fv;
  gl_uniform_mat_fv_fn UniformMatrix4fv;
  void (*DrawArrays)(unsigned, int, int);
  void (*BindBuffer)(unsigned, unsigned);
} SjMeshGL;

typedef struct {
  unsigned source, program;
  unsigned count;
  struct { unsigned type; int from, to; } uniforms[32];
} SjMeshProgram;

static SjMeshGL g_mesh_gl;
static SjMeshProgram g_mesh_programs[2];
static void *(*g_mesh_bind_vertices)(void *);

static int sj_mesh_gl_load(void)
{
  HMODULE mod = GetModuleHandleA("libGLESv2.dll");
  if (!mod) return 0;
#define SJ_MESH_PROC(name) do { \
    FARPROC fn = GetProcAddress(mod, "gl" #name); \
    if (!fn) return 0; \
    memcpy(&g_mesh_gl.name, &fn, sizeof(fn)); \
  } while (0)
  SJ_MESH_PROC(GetIntegerv);
  SJ_MESH_PROC(GetProgramiv);
  SJ_MESH_PROC(GetAttachedShaders);
  SJ_MESH_PROC(GetShaderiv);
  SJ_MESH_PROC(GetShaderSource);
  SJ_MESH_PROC(CreateShader);
  SJ_MESH_PROC(ShaderSource);
  SJ_MESH_PROC(CompileShader);
  SJ_MESH_PROC(DeleteShader);
  SJ_MESH_PROC(CreateProgram);
  SJ_MESH_PROC(AttachShader);
  SJ_MESH_PROC(BindAttribLocation);
  SJ_MESH_PROC(GetAttribLocation);
  SJ_MESH_PROC(LinkProgram);
  SJ_MESH_PROC(DeleteProgram);
  SJ_MESH_PROC(UseProgram);
  SJ_MESH_PROC(GetActiveUniform);
  SJ_MESH_PROC(GetUniformLocation);
  SJ_MESH_PROC(GetUniformfv);
  SJ_MESH_PROC(Uniform1i);
  SJ_MESH_PROC(Uniform3fv);
  SJ_MESH_PROC(Uniform4fv);
  SJ_MESH_PROC(UniformMatrix4fv);
  SJ_MESH_PROC(DrawArrays);
  SJ_MESH_PROC(BindBuffer);
#undef SJ_MESH_PROC
  return 1;
}

/* GLES2 requires constant sampler indices. Leave the existing lightmap,
** ocean and effects on 3, 4 and 2. Preserve platform-specific preambles,
** precision, pass defines and the rest of DST's lighting/blending code. */
static char *sj_mesh_fragment(const char *src)
{
  static const char decl[] =
    "uniform sampler2D sjPage2, sjPage3, sjPage4;\n";
  static const char select_page[] =
    "if (PS_TEXCOORD.z < 0.5) colour = texture2D(SAMPLER[0], PS_TEXCOORD.xy);\n"
    "else if (PS_TEXCOORD.z < 1.5) colour = texture2D(SAMPLER[1], PS_TEXCOORD.xy);\n"
    "else if (PS_TEXCOORD.z < 2.5) colour = texture2D(sjPage2, PS_TEXCOORD.xy);\n"
    "else if (PS_TEXCOORD.z < 3.5) colour = texture2D(sjPage3, PS_TEXCOORD.xy);\n"
    "else colour = texture2D(sjPage4, PS_TEXCOORD.xy);\n";
  const char *main_fn = strstr(src, "void main()");
  const char *var = main_fn ? strstr(main_fn, "vec4 colour;") : NULL;
  const char *a = var ? strstr(var, "#if defined( TRIPLE_ATLAS )") : NULL;
  const char *b = a ? strstr(a, "#endif") : NULL;
  const char *test = a ? strstr(a, "if( PS_TEXCOORD.z < 0.5 )") : NULL;
  char *copy, *p;
  if (!b || !test || test >= b || !strstr(src, "uniform sampler2D SAMPLER[")) return NULL;
  copy = malloc(strlen(src) + sizeof(decl) + sizeof(select_page));
  if (!copy) return NULL;
  p = memcpy(copy, src, main_fn-src);
  p += main_fn-src;
  memcpy(p, decl, sizeof(decl)-1);
  p += sizeof(decl)-1;
  memcpy(p, main_fn, a-main_fn);
  p += a-main_fn;
  memcpy(p, select_page, sizeof(select_page)-1);
  strcpy(p+sizeof(select_page)-1, b+6);
  return copy;
}

/* Reflect once. Only these floating-point types occur in the two ordinary
** world passes. Never assume that relinking preserves uniform locations. */
static int sj_mesh_uniforms(SjMeshProgram *v, unsigned program)
{
  SjMeshGL *gl = &g_mesh_gl;
  int i, count = 0, prev = 0, samplers[8];
  gl->GetProgramiv(program, 0x8b86, &count); /* ACTIVE_UNIFORMS */
  if (count <= 0 || count > 32) return 0;
  for (i = 0; i < count; ++i) {
    char name[96];
    int from, to, len = 0, size = 0;
    unsigned type = 0;
    gl->GetActiveUniform(program, i, sizeof(name), &len, &size, &type, name);
    if (len <= 0 || len >= (int)sizeof(name)-1) return 0;
    if (type == 0x8b5e) { /* SAMPLER_2D */
      if (strcmp(name,"SAMPLER[0]") && strcmp(name,"SAMPLER") &&
          strcmp(name,"sjPage2") && strcmp(name,"sjPage3") && strcmp(name,"sjPage4"))
        return 0;
      continue;
    }
    if (size != 1 || (type != 0x8b51 && type != 0x8b52 && type != 0x8b5c)) return 0;
    from = gl->GetUniformLocation(v->source, name);
    to = gl->GetUniformLocation(program, name);
    if (from < 0 || to < 0) return 0;
    v->uniforms[v->count].type = type;
    v->uniforms[v->count].from = from;
    v->uniforms[v->count++].to = to;
  }
  for (i = 0; i < 8; ++i) {
    char name[16];
    if (i < 5) snprintf(name, sizeof(name), "SAMPLER[%d]", i);
    else snprintf(name, sizeof(name), "sjPage%d", i-3);
    samplers[i] = gl->GetUniformLocation(program, name);
    if (samplers[i] < 0 && (i < 2 || i >= 5)) return 0;
  }
  gl->GetIntegerv(0x8b8d, &prev); /* CURRENT_PROGRAM */
  gl->UseProgram(program);
  for (i = 0; i < 8; ++i)
    if (samplers[i] >= 0) gl->Uniform1i(samplers[i], i);
  gl->UseProgram((unsigned)prev);
  return 1;
}

static char *sj_mesh_read_fragment(unsigned program, unsigned *vertex)
{
  SjMeshGL *gl = &g_mesh_gl;
  unsigned shaders[2], fragment = 0;
  int i, n = 0, type, len = 0;
  char *src;
  *vertex = 0;
  gl->GetAttachedShaders(program, 2, &n, shaders);
  for (i = 0; i < n; ++i) {
    type = 0;
    gl->GetShaderiv(shaders[i], 0x8b4f, &type); /* SHADER_TYPE */
    if (type == 0x8b31) *vertex = shaders[i];
    if (type == 0x8b30) fragment = shaders[i];
  }
  if (!*vertex || !fragment) return NULL;
  gl->GetShaderiv(fragment, 0x8b88, &len); /* SHADER_SOURCE_LENGTH */
  if (len <= 1 || len > 65536 || !(src = calloc(1, len))) return NULL;
  gl->GetShaderSource(fragment, len, NULL, src);
  return src;
}

/* A mod may replace anim.ksh in place. Only a known world fragment shader
** has the zero-output property used by the transparent colour pass. */
static int sj_mesh_stock_world(void *r)
{
  void *manager = (void *)sj_mesh_ptr(r, 0x1b8);
  void *shader;
  unsigned program;
  LONG generation;
  if (!manager || !g_mesh_api.can_upload()) return 0;
  shader = g_mesh_api.resource(manager, *g_mesh_api.shader);
  if (!shader || !(program = sj_mesh_u32(shader, 0xec))) return 0;
  generation = InterlockedCompareExchange(&g_mesh_generation, 0, 0);
  if (program != g_mesh.checked_program || generation != g_mesh.checked_generation) {
    unsigned vertex;
    char *src = sj_mesh_gl_load() ? sj_mesh_read_fragment(program, &vertex) : NULL;
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t i;
    g_mesh.checked_program = program;
    g_mesh.checked_generation = generation;
    g_mesh.stock_world = 0;
    if (!src) return 0;
    for (i = 0; src[i]; ++i)
      hash = (hash ^ (unsigned char)src[i]) * UINT64_C(1099511628211);
    /* FNV-1a over the Build 765779 anim.ksh fragment, including CRLF. */
    g_mesh.stock_world = i == 7686 && hash == UINT64_C(0x53b15095d35774d3);
    free(src);
  }
  return g_mesh.stock_world;
}

static const char *sj_mesh_link(SjMeshProgram *v)
{
  SjMeshGL *gl = &g_mesh_gl;
  unsigned vertex, fs, program;
  int units = 0, attr, ok = 0;
  char *src, *variant;
  const char *code;
  if (!sj_mesh_gl_load()) return "GLES2 exports";
  gl->GetIntegerv(0x8872, &units); /* MAX_TEXTURE_IMAGE_UNITS */
  if (units < 8) return "texture units";
  attr = gl->GetAttribLocation(v->source, "POS2D_UV");
  if (attr < 0) return "vertex format";
  src = sj_mesh_read_fragment(v->source, &vertex);
  if (!src) return "fragment source";
  variant = sj_mesh_fragment(src);
  free(src);
  if (!variant) return "unknown atlas selector";
  fs = gl->CreateShader(0x8b30);
  if (!fs) { free(variant); return "fragment allocation"; }
  code = variant;
  gl->ShaderSource(fs, 1, &code, NULL);
  free(variant);
  gl->CompileShader(fs);
  gl->GetShaderiv(fs, 0x8b81, &ok); /* COMPILE_STATUS */
  if (!ok) { gl->DeleteShader(fs); return "fragment compile"; }
  program = gl->CreateProgram();
  if (!program) { gl->DeleteShader(fs); return "program allocation"; }
  gl->AttachShader(program, vertex);
  gl->AttachShader(program, fs);
  gl->DeleteShader(fs);
  gl->BindAttribLocation(program, attr, "POS2D_UV");
  gl->LinkProgram(program);
  ok = 0;
  gl->GetProgramiv(program, 0x8b82, &ok); /* LINK_STATUS */
  if (!ok || !sj_mesh_uniforms(v, program)) {
    gl->DeleteProgram(program);
    return ok ? "uniform layout" : "program link";
  }
  v->program = program;
  return NULL;
}

static void sj_mesh_program_reset(SjMeshProgram *v)
{
  if (v->program) g_mesh_gl.DeleteProgram(v->program);
  memset(v, 0, sizeof(*v));
}

static SjMeshProgram *sj_mesh_prepare(void *r, void **shader)
{
  uint32_t id = sj_mesh_u32(r, 0x2c), program;
  SjMeshProgram *v = &g_mesh_programs[id == *g_mesh_api.bloom_shader];
  void *manager = (void *)sj_mesh_ptr(r, 0x1b8);
  if (!manager || !g_mesh_bind_vertices) return NULL;
  *shader = g_mesh_api.resource(manager, id);
  if (!*shader || !(program = sj_mesh_u32(*shader, 0xec))) return NULL;
  if (v->source != program) {
    const char *err;
    sj_mesh_program_reset(v);
    v->source = program;
    err = sj_mesh_link(v);
    if (g_opt_log)
      g_opt_log("AnimMeshCache shader=%u five-page variant: %s", id, err ? err : "ready");
  }
  return v->program ? v : NULL;
}

/* Mirror DrawPrimitive at 0x379e10 through ApplyUniforms so DST's version
** counters and the optional uniform cache still describe the stock program.
** The private program is active only for our own GL draws. */
static void sj_mesh_begin(void *r, const void *world, void *shader)
{
  SjMeshGL *gl = &g_mesh_gl;
  void (*begin)(void *) = (void (*)(void *))sj_mesh_ptr((void *)sj_mesh_ptr(r, 0), 16);
  apply_uniforms_fn apply = (apply_uniforms_fn)sj_mesh_ptr((void *)sj_mesh_ptr(shader, 0), 16);
  begin(r);
  g_mesh_api.push_matrix(r, 7, world);
  g_mesh_bind_vertices(r);
  apply(shader, (void *)sj_mesh_ptr(r, 0x188), (uint8_t *)r + 16);
  if (sj_mesh_u32(r, 0x20) != UINT32_MAX) {
    gl->BindBuffer(0x8893, 0);
    *(uint32_t *)((uint8_t *)r + 0x20) = UINT32_MAX;
  }
}

static void sj_mesh_use_wide(const SjMeshProgram *v)
{
  SjMeshGL *gl = &g_mesh_gl;
  unsigned i;
  gl->UseProgram(v->program);
  for (i = 0; i < v->count; ++i) {
    float data[16];
    int loc = v->uniforms[i].to;
    gl->GetUniformfv(v->source, v->uniforms[i].from, data);
    switch (v->uniforms[i].type) {
    case 0x8b51: gl->Uniform3fv(loc, 1, data); break;
    case 0x8b52: gl->Uniform4fv(loc, 1, data); break;
    case 0x8b5c: gl->UniformMatrix4fv(loc, 1, 0, data); break;
    }
  }
}

static void sj_mesh_draw_wide(void *r, const void *world, uint32_t count,
                              void *shader, const SjMeshProgram *v, uint32_t first)
{
  SjMeshGL *gl = &g_mesh_gl;
  sj_mesh_begin(r, world, shader);
  sj_mesh_use_wide(v);
  gl->DrawArrays(4, first, count); /* GL_TRIANGLES */
  gl->UseProgram(v->source);
  g_mesh_api.pop(r, 7);
}

#endif
