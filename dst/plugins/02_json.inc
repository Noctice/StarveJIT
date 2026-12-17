/* --- Minimal Strict JSON Parser for plugin.json -------------------------- */

typedef struct SJPluginManifest {
  char modname[256];
  char canon_root[SJ_PATH_MAX];
  char id[SJ_PLUGIN_ID_MAX + 1];
  int has_lua;
  int has_native;
  char lua_entry[1024];
  char requires_ids[SJ_PLUGIN_MAX_DEPS][SJ_PLUGIN_ID_MAX + 1];
  int n_requires;
  char provides_ids[SJ_PLUGIN_MAX_DEPS][SJ_PLUGIN_ID_MAX + 1];
  int n_provides;
  int mod_lua_idx; /* 1-based index into owners array on Lua stack */
} SJPluginManifest;

typedef struct SJJsonParser {
  const char *p;
  const char *end;
  int depth;
  char err[256];
} SJJsonParser;

static void sj_json_skip_ws(SJJsonParser *jp)
{
  while (jp->p < jp->end) {
    char c = *jp->p;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      jp->p++;
    else
      break;
  }
}

static int sj_hex_val(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

static int sj_json_parse_hex4(SJJsonParser *jp, uint32_t *out)
{
  uint32_t v = 0;
  int i;
  if (jp->end - jp->p < 4) return 0;
  for (i = 0; i < 4; i++) {
    int d = sj_hex_val(jp->p[i]);
    if (d < 0) return 0;
    v = (v << 4) | (uint32_t)d;
  }
  jp->p += 4;
  *out = v;
  return 1;
}

static int sj_append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp)
{
  if (!out) return 1;
  if (cp < 0x80) {
    if (*pos + 1 >= cap) return 0;
    out[(*pos)++] = (char)cp;
  } else if (cp < 0x800) {
    if (*pos + 2 >= cap) return 0;
    out[(*pos)++] = (char)(0xC0 | (cp >> 6));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    if (*pos + 3 >= cap) return 0;
    out[(*pos)++] = (char)(0xE0 | (cp >> 12));
    out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else if (cp <= 0x10FFFF) {
    if (*pos + 4 >= cap) return 0;
    out[(*pos)++] = (char)(0xF0 | (cp >> 18));
    out[(*pos)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else {
    return 0;
  }
  return 1;
}

static int sj_json_parse_string(SJJsonParser *jp, char *out, size_t out_cap)
{
  size_t pos = 0;
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end || *jp->p != '"') {
    snprintf(jp->err, sizeof(jp->err), "expected JSON string");
    return 0;
  }
  jp->p++;
  while (jp->p < jp->end) {
    unsigned char c = (unsigned char)*jp->p++;
    if (c == '"') {
      if (out && out_cap > 0) out[pos] = '\0';
      return 1;
    }
    if (c < 0x20) {
      snprintf(jp->err, sizeof(jp->err), "unescaped control character in string");
      return 0;
    }
    if (c == '\\') {
      if (jp->p >= jp->end) {
        snprintf(jp->err, sizeof(jp->err), "unterminated escape sequence");
        return 0;
      }
      c = (unsigned char)*jp->p++;
      switch (c) {
        case '"':  case '\\': case '/':
          if (!sj_append_utf8(out, out_cap, &pos, c)) goto toolong;
          break;
        case 'b': if (!sj_append_utf8(out, out_cap, &pos, '\b')) goto toolong; break;
        case 'f': if (!sj_append_utf8(out, out_cap, &pos, '\f')) goto toolong; break;
        case 'n': if (!sj_append_utf8(out, out_cap, &pos, '\n')) goto toolong; break;
        case 'r': if (!sj_append_utf8(out, out_cap, &pos, '\r')) goto toolong; break;
        case 't': if (!sj_append_utf8(out, out_cap, &pos, '\t')) goto toolong; break;
        case 'u': {
          uint32_t u1 = 0, cp = 0;
          if (!sj_json_parse_hex4(jp, &u1)) {
            snprintf(jp->err, sizeof(jp->err), "invalid \\uXXXX escape");
            return 0;
          }
          if (u1 >= 0xD800 && u1 <= 0xDBFF) {
            uint32_t u2 = 0;
            if (jp->end - jp->p >= 2 && jp->p[0] == '\\' && jp->p[1] == 'u') {
              jp->p += 2;
              if (!sj_json_parse_hex4(jp, &u2) || u2 < 0xDC00 || u2 > 0xDFFF) {
                snprintf(jp->err, sizeof(jp->err), "invalid UTF-16 surrogate pair");
                return 0;
              }
              cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
            } else {
              snprintf(jp->err, sizeof(jp->err), "unpaired UTF-16 surrogate");
              return 0;
            }
          } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
            snprintf(jp->err, sizeof(jp->err), "unpaired UTF-16 low surrogate");
            return 0;
          } else {
            cp = u1;
          }
          if (cp == 0) {
            snprintf(jp->err, sizeof(jp->err), "NUL byte in JSON string");
            return 0;
          }
          if (!sj_append_utf8(out, out_cap, &pos, cp)) goto toolong;
          break;
        }
        default:
          snprintf(jp->err, sizeof(jp->err), "unknown escape '\\%c'", (char)c);
          return 0;
      }
    } else {
      if (out) {
        if (pos + 1 >= out_cap) goto toolong;
        out[pos++] = (char)c;
      }
    }
  }
  snprintf(jp->err, sizeof(jp->err), "unterminated JSON string");
  return 0;

toolong:
  snprintf(jp->err, sizeof(jp->err), "JSON string exceeds max length");
  return 0;
}

static int sj_json_skip_value(SJJsonParser *jp);

static int sj_json_skip_object(SJJsonParser *jp)
{
  if (++jp->depth > SJ_JSON_MAX_DEPTH) {
    snprintf(jp->err, sizeof(jp->err), "JSON nesting too deep");
    return 0;
  }
  jp->p++; /* '{' */
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == '}') {
    jp->p++;
    jp->depth--;
    return 1;
  }
  for (;;) {
    if (!sj_json_parse_string(jp, NULL, 0)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end || *jp->p != ':') {
      snprintf(jp->err, sizeof(jp->err), "expected ':' in object");
      return 0;
    }
    jp->p++;
    if (!sj_json_skip_value(jp)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated object");
      return 0;
    }
    if (*jp->p == '}') {
      jp->p++;
      jp->depth--;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or '}' in object");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_skip_array(SJJsonParser *jp)
{
  if (++jp->depth > SJ_JSON_MAX_DEPTH) {
    snprintf(jp->err, sizeof(jp->err), "JSON nesting too deep");
    return 0;
  }
  jp->p++; /* '[' */
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == ']') {
    jp->p++;
    jp->depth--;
    return 1;
  }
  for (;;) {
    if (!sj_json_skip_value(jp)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated array");
      return 0;
    }
    if (*jp->p == ']') {
      jp->p++;
      jp->depth--;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or ']' in array");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_skip_number(SJJsonParser *jp)
{
  if (jp->p < jp->end && *jp->p == '-') jp->p++;
  if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
    snprintf(jp->err, sizeof(jp->err), "invalid JSON number");
    return 0;
  }
  if (*jp->p == '0') {
    jp->p++;
  } else {
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  if (jp->p < jp->end && *jp->p == '.') {
    jp->p++;
    if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
      snprintf(jp->err, sizeof(jp->err), "invalid JSON fraction");
      return 0;
    }
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  if (jp->p < jp->end && (*jp->p == 'e' || *jp->p == 'E')) {
    jp->p++;
    if (jp->p < jp->end && (*jp->p == '+' || *jp->p == '-')) jp->p++;
    if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
      snprintf(jp->err, sizeof(jp->err), "invalid JSON exponent");
      return 0;
    }
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  return 1;
}

static int sj_json_skip_value(SJJsonParser *jp)
{
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end) {
    snprintf(jp->err, sizeof(jp->err), "unexpected EOF in JSON");
    return 0;
  }
  switch (*jp->p) {
    case '"': return sj_json_parse_string(jp, NULL, 0);
    case '{': return sj_json_skip_object(jp);
    case '[': return sj_json_skip_array(jp);
    case 't':
      if (jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) { jp->p += 4; return 1; }
      break;
    case 'f':
      if (jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) { jp->p += 5; return 1; }
      break;
    case 'n':
      if (jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) { jp->p += 4; return 1; }
      break;
    default:
      if (*jp->p == '-' || isdigit((unsigned char)*jp->p))
        return sj_json_skip_number(jp);
      break;
  }
  snprintf(jp->err, sizeof(jp->err), "unexpected token in JSON");
  return 0;
}

static int sj_json_parse_id_array(SJJsonParser *jp,
                                  char out[][SJ_PLUGIN_ID_MAX + 1],
                                  int *n_out,
                                  int reject_reserved)
{
  *n_out = 0;
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end || *jp->p != '[') {
    snprintf(jp->err, sizeof(jp->err), "expected array of strings");
    return 0;
  }
  jp->p++;
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == ']') {
    jp->p++;
    return 1;
  }
  for (;;) {
    char item[SJ_PLUGIN_ID_MAX + 1];
    if (!sj_json_parse_string(jp, item, sizeof(item))) return 0;
    if (!sj_is_safe_id(item, SJ_PLUGIN_ID_MAX)) {
      snprintf(jp->err, sizeof(jp->err), "invalid service/plugin ID '%s'", item);
      return 0;
    }
    if (reject_reserved &&
        (strcmp(item, "vm.luajit") == 0 || strcmp(item, "io2") == 0 ||
         strcmp(item, "core.vm") == 0)) {
      snprintf(jp->err, sizeof(jp->err), "cannot provide reserved service '%s'", item);
      return 0;
    }
    if (*n_out >= SJ_PLUGIN_MAX_DEPS) {
      snprintf(jp->err, sizeof(jp->err), "too many dependency entries");
      return 0;
    }
    strcpy(out[(*n_out)++], item);
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated array");
      return 0;
    }
    if (*jp->p == ']') {
      jp->p++;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or ']' in string array");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_parse_lua_section(SJJsonParser *jp, SJPluginManifest *m)
{
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
    jp->p += 4;
    return 1;
  }
  if (jp->p >= jp->end || *jp->p != '{') {
    snprintf(jp->err, sizeof(jp->err), "'lua' must be a JSON object");
    return 0;
  }
  m->has_lua = 1;
  jp->p++;
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == '}') {
    jp->p++;
    return 1;
  }
  for (;;) {
    char key[128];
    if (!sj_json_parse_string(jp, key, sizeof(key))) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end || *jp->p != ':') {
      snprintf(jp->err, sizeof(jp->err), "expected ':' in 'lua' object");
      return 0;
    }
    jp->p++;
    if (strcmp(key, "entry") == 0) {
      if (!sj_json_parse_string(jp, m->lua_entry, sizeof(m->lua_entry))) return 0;
    } else if (strcmp(key, "requires") == 0) {
      if (!sj_json_parse_id_array(jp, m->requires_ids, &m->n_requires, 0)) return 0;
    } else if (strcmp(key, "provides") == 0) {
      if (!sj_json_parse_id_array(jp, m->provides_ids, &m->n_provides, 1)) return 0;
    } else {
      if (!sj_json_skip_value(jp)) return 0;
    }
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated 'lua' object");
      return 0;
    }
    if (*jp->p == '}') {
      jp->p++;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or '}' in 'lua' object");
      return 0;
    }
    jp->p++;
  }
}

static int sj_parse_plugin_json(const char *data, size_t len,
                                SJPluginManifest *m,
                                char *err_out, size_t err_cap)
{
  SJJsonParser jp;
  memset(&jp, 0, sizeof(jp));
  /* Strip optional UTF-8 BOM. */
  if (len >= 3 &&
      (unsigned char)data[0] == 0xEF &&
      (unsigned char)data[1] == 0xBB &&
      (unsigned char)data[2] == 0xBF) {
    data += 3;
    len -= 3;
  }
  jp.p = data;
  jp.end = data + len;

  sj_json_skip_ws(&jp);
  if (jp.p >= jp.end || *jp.p != '{') {
    snprintf(err_out, err_cap, "plugin.json root must be a JSON object");
    return 0;
  }
  jp.p++;
  sj_json_skip_ws(&jp);
  if (jp.p < jp.end && *jp.p == '}') {
    jp.p++;
  } else {
    for (;;) {
      char key[128];
      if (!sj_json_parse_string(&jp, key, sizeof(key))) goto fail;
      sj_json_skip_ws(&jp);
      if (jp.p >= jp.end || *jp.p != ':') {
        snprintf(jp.err, sizeof(jp.err), "expected ':' in root object");
        goto fail;
      }
      jp.p++;
      if (strcmp(key, "id") == 0) {
        if (!sj_json_parse_string(&jp, m->id, sizeof(m->id))) goto fail;
      } else if (strcmp(key, "lua") == 0) {
        if (!sj_json_parse_lua_section(&jp, m)) goto fail;
      } else if (strcmp(key, "native") == 0) {
        sj_json_skip_ws(&jp);
        if (jp.end - jp.p >= 4 && memcmp(jp.p, "null", 4) == 0 &&
            (jp.end - jp.p == 4 || jp.p[4] == ',' || jp.p[4] == '}' ||
             jp.p[4] == ' ' || jp.p[4] == '\t' || jp.p[4] == '\r' || jp.p[4] == '\n')) {
          jp.p += 4;
        } else {
          m->has_native = 1;
          if (!sj_json_skip_value(&jp)) goto fail;
        }
      } else {
        if (!sj_json_skip_value(&jp)) goto fail;
      }
      sj_json_skip_ws(&jp);
      if (jp.p >= jp.end) {
        snprintf(jp.err, sizeof(jp.err), "unterminated root object");
        goto fail;
      }
      if (*jp.p == '}') {
        jp.p++;
        break;
      }
      if (*jp.p != ',') {
        snprintf(jp.err, sizeof(jp.err), "expected ',' or '}' in root object");
        goto fail;
      }
      jp.p++;
    }
  }
  sj_json_skip_ws(&jp);
  if (jp.p != jp.end) {
    snprintf(jp.err, sizeof(jp.err), "trailing characters after JSON object");
    goto fail;
  }

  /* Semantic validation */
  if (!sj_is_safe_id(m->id, SJ_PLUGIN_ID_MAX) || strcmp(m->id, "core.vm") == 0) {
    snprintf(err_out, err_cap, "missing or invalid plugin id '%s'", m->id);
    return 0;
  }
  if (m->has_lua && !sj_validate_relpath(m->lua_entry)) {
    snprintf(err_out, err_cap, "missing or invalid lua.entry '%.160s'", m->lua_entry);
    return 0;
  }
  return 1;

fail:
  snprintf(err_out, err_cap, "%s", jp.err[0] ? jp.err : "JSON parse error");
  return 0;
}

