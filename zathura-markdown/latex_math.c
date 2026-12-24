/* SPDX-License-Identifier: Zlib */

#include "latex_math.h"
#include "utils.h"

#include <girara/log.h>
#include <glib-2.0/glib.h>
#include <glib/gstdio.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MATH_PNG_DPI 288.0
#define MATH_SVG_CACHE_VERSION "svg-v1"
#define MATH_PNG_CACHE_VERSION "png-v1-288"
#define MATH_PLACEHOLDER_PREFIX "ZATHURAMARKDOWNMATH"
#define MATH_CACHE_MAX_BYTES (50ULL * 1024ULL * 1024ULL)
#define MATH_CACHE_MAX_FILES 2000U

typedef enum {
  MATH_FORMAT_NONE = 0,
  MATH_FORMAT_SVG,
  MATH_FORMAT_PNG,
} math_format_t;

typedef struct {
  char* tex;
  char* raw;
  char* key_svg;
  char* key_png;
  char* placeholder;
  bool is_display;
  math_format_t format;
  double depth_pt;     /* used by SVG inline math */
  guint32 width_px;    /* used by PNG fallback */
  guint32 height_px;
  int depth_px;
  char* png_b64;
} math_entry_t;

struct markdown_math_ctx_s {
  GPtrArray* entries; /* math_entry_t* */
  GHashTable* by_tex; /* "(D|I)\n<tex>" -> math_entry_t* (borrowed) */
  char* preamble;     /* optional user math-preamble.tex */
  char* preamble_hash;
};

static void math_entry_free(gpointer data) {
  math_entry_t* entry = data;
  if (entry == NULL) {
    return;
  }
  g_free(entry->tex);
  g_free(entry->raw);
  g_free(entry->key_svg);
  g_free(entry->key_png);
  g_free(entry->placeholder);
  g_free(entry->png_b64);
  g_free(entry);
}

void markdown_math_ctx_free(markdown_math_ctx_t* ctx) {
  if (ctx == NULL) {
    return;
  }
  g_hash_table_destroy(ctx->by_tex);
  g_ptr_array_free(ctx->entries, TRUE);
  g_free(ctx->preamble);
  g_free(ctx->preamble_hash);
  g_free(ctx);
}

static char* make_cache_key(const char* version, const char* preamble_hash, const char* tex, bool is_display) {
  GChecksum* csum  = g_checksum_new(G_CHECKSUM_SHA256);
  const char* mode = is_display ? "D\n" : "I\n";
  g_checksum_update(csum, (const guchar*)version, strlen(version));
  g_checksum_update(csum, (const guchar*)"\n", 1);
  if (preamble_hash != NULL) {
    g_checksum_update(csum, (const guchar*)preamble_hash, strlen(preamble_hash));
    g_checksum_update(csum, (const guchar*)"\n", 1);
  }
  g_checksum_update(csum, (const guchar*)mode, 2);
  g_checksum_update(csum, (const guchar*)tex, strlen(tex));
  char* key = g_strdup(g_checksum_get_string(csum));
  g_checksum_free(csum);
  return key;
}

static bool has_non_space(const char* s, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (!g_ascii_isspace(s[i])) {
      return true;
    }
  }
  return false;
}

static char* trim_dup(const char* s, size_t len) {
  size_t start = 0;
  size_t end   = len;
  while (start < end && g_ascii_isspace(s[start])) {
    start++;
  }
  while (end > start && g_ascii_isspace(s[end - 1])) {
    end--;
  }
  return g_strndup(s + start, end - start);
}

static const char* add_entry(markdown_math_ctx_t* ctx, const char* raw, size_t raw_len, const char* tex_body,
                             size_t tex_len, bool is_display) {
  char* tex      = trim_dup(tex_body, tex_len);
  char* map_key  = g_strdup_printf("%c\n%s", is_display ? 'D' : 'I', tex);

  math_entry_t* existing = g_hash_table_lookup(ctx->by_tex, map_key);
  if (existing != NULL) {
    g_free(tex);
    g_free(map_key);
    return existing->placeholder;
  }

  math_entry_t* entry = g_new0(math_entry_t, 1);
  entry->tex          = tex;
  entry->raw          = g_strndup(raw, raw_len);
  entry->key_svg      = make_cache_key(MATH_SVG_CACHE_VERSION, ctx->preamble_hash, tex, is_display);
  entry->key_png      = make_cache_key(MATH_PNG_CACHE_VERSION, ctx->preamble_hash, tex, is_display);
  entry->is_display   = is_display;
  entry->placeholder  = g_strdup_printf("%s%c%uZ", MATH_PLACEHOLDER_PREFIX, is_display ? 'D' : 'I', ctx->entries->len);

  g_ptr_array_add(ctx->entries, entry);
  g_hash_table_insert(ctx->by_tex, map_key, entry);
  return entry->placeholder;
}

static bool match_fence(const char* s, size_t len, size_t i, char* out_char, size_t* out_count) {
  size_t p      = i;
  size_t spaces = 0;
  while (p < len && s[p] == ' ' && spaces < 3) {
    p++;
    spaces++;
  }
  if (p >= len || (s[p] != '`' && s[p] != '~')) {
    return false;
  }
  char fc      = s[p];
  size_t count = 0;
  while (p < len && s[p] == fc) {
    p++;
    count++;
  }
  if (count < 3) {
    return false;
  }
  *out_char  = fc;
  *out_count = count;
  return true;
}

static bool find_closing_pair(const char* s, size_t len, size_t start, char c0, char c1, size_t* out_end) {
  for (size_t j = start; j + 1 < len; j++) {
    if (c0 == '\\' && s[j] == '\\') {
      if (s[j + 1] == c1) {
        *out_end = j;
        return true;
      }
      j++;
      continue;
    }
    if (s[j] == '\\' && s[j + 1] == '\\') {
      j++;
      continue;
    }
    if (c0 == '$' && s[j] == '\\' && s[j + 1] == '$') {
      j++;
      continue;
    }
    if (s[j] == c0 && s[j + 1] == c1) {
      *out_end = j;
      return true;
    }
  }
  return false;
}

static bool find_closing_single_dollar(const char* s, size_t len, size_t start, size_t* out_end) {
  if (start >= len || g_ascii_isspace(s[start])) {
    return false;
  }
  bool prev_newline = false;
  for (size_t j = start; j < len; j++) {
    if (s[j] == '\\') {
      prev_newline = false;
      j++;
      continue;
    }
    if (s[j] == '\n') {
      if (prev_newline) {
        return false;
      }
      prev_newline = true;
      continue;
    }
    if (!g_ascii_isspace(s[j])) {
      prev_newline = false;
    }
    if (s[j] == '$') {
      if (j == start || g_ascii_isspace(s[j - 1])) {
        return false;
      }
      if (j + 1 < len && (s[j + 1] == '$' || g_ascii_isdigit(s[j + 1]))) {
        return false;
      }
      *out_end = j;
      return true;
    }
  }
  return false;
}

char* markdown_math_extract(const char* markdown, size_t length, markdown_math_ctx_t** out_ctx) {
  *out_ctx = NULL;
  if (markdown == NULL || length == 0) {
    return g_strndup(markdown != NULL ? markdown : "", length);
  }

  markdown_math_ctx_t* ctx = g_new0(markdown_math_ctx_t, 1);
  ctx->entries             = g_ptr_array_new_with_free_func(math_entry_free);
  ctx->by_tex              = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  ctx->preamble            = markdown_config_read_file("math-preamble.tex");
  if (ctx->preamble != NULL) {
    ctx->preamble_hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, ctx->preamble, -1);
  }

  GString* out = g_string_sized_new(length + 64);

  bool at_line_start  = true;
  bool in_fence       = false;
  char fence_char     = 0;
  size_t fence_count  = 0;
  size_t inline_ticks = 0;

  size_t i = 0;
  while (i < length) {
    if (at_line_start && inline_ticks == 0) {
      char fc     = 0;
      size_t fcnt = 0;
      if (match_fence(markdown, length, i, &fc, &fcnt)) {
        if (!in_fence) {
          in_fence    = true;
          fence_char  = fc;
          fence_count = fcnt;
        } else if (fc == fence_char && fcnt >= fence_count) {
          size_t q = i;
          while (q < length && markdown[q] == ' ') {
            q++;
          }
          while (q < length && markdown[q] == fc) {
            q++;
          }
          while (q < length && (markdown[q] == ' ' || markdown[q] == '\t')) {
            q++;
          }
          if (q >= length || markdown[q] == '\n' || markdown[q] == '\r') {
            in_fence = false;
          }
        }
        size_t line_end = i;
        while (line_end < length && markdown[line_end] != '\n') {
          line_end++;
        }
        if (line_end < length && markdown[line_end] == '\n') {
          line_end++;
        }
        g_string_append_len(out, markdown + i, line_end - i);
        i             = line_end;
        at_line_start = true;
        continue;
      }
    }

    if (in_fence) {
      char c = markdown[i++];
      g_string_append_c(out, c);
      at_line_start = (c == '\n');
      continue;
    }

    if (markdown[i] == '`') {
      size_t run = 0;
      while (i + run < length && markdown[i + run] == '`') {
        run++;
      }
      g_string_append_len(out, markdown + i, run);
      i += run;
      if (inline_ticks == 0) {
        inline_ticks = run;
      } else if (run == inline_ticks) {
        inline_ticks = 0;
      }
      at_line_start = false;
      continue;
    }

    if (inline_ticks > 0) {
      char c = markdown[i++];
      g_string_append_c(out, c);
      at_line_start = (c == '\n');
      continue;
    }

    if (markdown[i] == '\\' && i + 1 < length) {
      char next = markdown[i + 1];
      if (next == '\\' || next == '$') {
        g_string_append_len(out, markdown + i, 2);
        i += 2;
        at_line_start = false;
        continue;
      }

      if (next == '[') {
        size_t end = 0;
        if (find_closing_pair(markdown, length, i + 2, '\\', ']', &end) &&
            has_non_space(markdown + i + 2, end - (i + 2))) {
          const char* ph = add_entry(ctx, markdown + i, (end + 2) - i, markdown + i + 2, end - (i + 2), true);
          g_string_append(out, ph);
          i             = end + 2;
          at_line_start = false;
          continue;
        }
      }

      if (next == '(') {
        size_t end = 0;
        if (find_closing_pair(markdown, length, i + 2, '\\', ')', &end) &&
            has_non_space(markdown + i + 2, end - (i + 2))) {
          const char* ph = add_entry(ctx, markdown + i, (end + 2) - i, markdown + i + 2, end - (i + 2), false);
          g_string_append(out, ph);
          i             = end + 2;
          at_line_start = false;
          continue;
        }
      }
    }

    if (markdown[i] == '$' && i + 1 < length && markdown[i + 1] == '$') {
      size_t end = 0;
      if (find_closing_pair(markdown, length, i + 2, '$', '$', &end) &&
          has_non_space(markdown + i + 2, end - (i + 2))) {
        const char* ph = add_entry(ctx, markdown + i, (end + 2) - i, markdown + i + 2, end - (i + 2), true);
        g_string_append(out, ph);
        i             = end + 2;
        at_line_start = false;
        continue;
      }
    }

    if (markdown[i] == '$') {
      size_t end = 0;
      if (find_closing_single_dollar(markdown, length, i + 1, &end) &&
          has_non_space(markdown + i + 1, end - (i + 1))) {
        const char* ph = add_entry(ctx, markdown + i, (end + 1) - i, markdown + i + 1, end - (i + 1), false);
        g_string_append(out, ph);
        i             = end + 1;
        at_line_start = false;
        continue;
      }
    }

    char c = markdown[i++];
    g_string_append_c(out, c);
    at_line_start = (c == '\n');
  }

  if (ctx->entries->len == 0) {
    markdown_math_ctx_free(ctx);
  } else {
    *out_ctx = ctx;
  }

  return g_string_free(out, FALSE);
}

static bool read_png_dimensions(const guchar* data, gsize len, guint32* out_w, guint32* out_h) {
  static const guchar sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  if (len < 24 || memcmp(data, sig, 8) != 0 || memcmp(data + 12, "IHDR", 4) != 0) {
    return false;
  }
  *out_w = ((guint32)data[16] << 24) | ((guint32)data[17] << 16) | ((guint32)data[18] << 8) | (guint32)data[19];
  *out_h = ((guint32)data[20] << 24) | ((guint32)data[21] << 16) | ((guint32)data[22] << 8) | (guint32)data[23];
  return (*out_w > 0 && *out_h > 0);
}

static bool load_svg_from_cache(const char* cache_dir, math_entry_t* e) {
  if (cache_dir == NULL) {
    return false;
  }
  char* svg_name  = g_strdup_printf("%s.svg", e->key_svg);
  char* meta_name = g_strdup_printf("%s.svgmeta", e->key_svg);
  char* svg_path  = g_build_filename(cache_dir, svg_name, NULL);
  char* meta_path = g_build_filename(cache_dir, meta_name, NULL);
  g_free(svg_name);
  g_free(meta_name);

  bool ok      = false;
  gchar* meta  = NULL;
  if (g_file_test(svg_path, G_FILE_TEST_IS_REGULAR) && g_file_get_contents(meta_path, &meta, NULL, NULL)) {
    e->depth_pt = g_ascii_strtod(meta, NULL);
    e->format   = MATH_FORMAT_SVG;
    ok          = true;
  }

  g_free(meta);
  g_free(svg_path);
  g_free(meta_path);
  return ok;
}

static void save_svg_to_cache(const char* cache_dir, const math_entry_t* e, const gchar* svg, gsize svg_len) {
  if (cache_dir == NULL) {
    return;
  }
  char d_buf[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(d_buf, sizeof(d_buf), "%.3f", e->depth_pt);
  char* svg_name  = g_strdup_printf("%s.svg", e->key_svg);
  char* meta_name = g_strdup_printf("%s.svgmeta", e->key_svg);
  char* svg_path  = g_build_filename(cache_dir, svg_name, NULL);
  char* meta_path = g_build_filename(cache_dir, meta_name, NULL);
  char* meta      = g_strdup_printf("%s\n", d_buf);

  g_file_set_contents(svg_path, svg, svg_len, NULL);
  g_file_set_contents(meta_path, meta, -1, NULL);

  g_free(meta);
  g_free(svg_name);
  g_free(meta_name);
  g_free(svg_path);
  g_free(meta_path);
}

static bool load_png_from_cache(const char* cache_dir, math_entry_t* e) {
  if (cache_dir == NULL) {
    return false;
  }
  char* png_name  = g_strdup_printf("%s.png", e->key_png);
  char* meta_name = g_strdup_printf("%s.meta", e->key_png);
  char* png_path  = g_build_filename(cache_dir, png_name, NULL);
  char* meta_path = g_build_filename(cache_dir, meta_name, NULL);
  g_free(png_name);
  g_free(meta_name);

  gchar* meta   = NULL;
  gchar* png    = NULL;
  gsize png_len = 0;
  bool ok       = false;

  if (g_file_get_contents(meta_path, &meta, NULL, NULL) && g_file_get_contents(png_path, &png, &png_len, NULL)) {
    guint32 w = 0, h = 0;
    int depth = 0;
    if (sscanf(meta, "%u %u %d", &w, &h, &depth) == 3 && w > 0 && h > 0 && png_len > 24) {
      e->width_px  = w;
      e->height_px = h;
      e->depth_px  = depth;
      e->png_b64   = g_base64_encode((const guchar*)png, png_len);
      e->format    = MATH_FORMAT_PNG;
      ok           = true;
    }
  }

  g_free(meta);
  g_free(png);
  g_free(png_path);
  g_free(meta_path);
  return ok;
}

static void save_png_to_cache(const char* cache_dir, const math_entry_t* e, const guchar* png, gsize png_len) {
  if (cache_dir == NULL) {
    return;
  }
  char* png_name  = g_strdup_printf("%s.png", e->key_png);
  char* meta_name = g_strdup_printf("%s.meta", e->key_png);
  char* png_path  = g_build_filename(cache_dir, png_name, NULL);
  char* meta_path = g_build_filename(cache_dir, meta_name, NULL);
  char* meta      = g_strdup_printf("%u %u %d\n", e->width_px, e->height_px, e->depth_px);

  g_file_set_contents(png_path, (const gchar*)png, png_len, NULL);
  g_file_set_contents(meta_path, meta, -1, NULL);

  g_free(meta);
  g_free(png_name);
  g_free(meta_name);
  g_free(png_path);
  g_free(meta_path);
}

static void append_preamble(GString* tex, const char* user_preamble) {
  g_string_append(tex,
                  "\\documentclass[11pt]{article}\n"
                  "\\usepackage{amsmath,amssymb,mathtools}\n"
                  "\\usepackage[active,tightpage]{preview}\n"
                  "\\pagestyle{empty}\n");
  if (user_preamble != NULL && user_preamble[0] != '\0') {
    g_string_append(tex, user_preamble);
    g_string_append_c(tex, '\n');
  }
}

static void parse_svg_depths(const char* stdout_str, GPtrArray* batch) {
  if (stdout_str == NULL) {
    return;
  }
  const char* p = stdout_str;
  while ((p = strstr(p, "ZMMETRIC:")) != NULL) {
    p += 9;
    char* end = NULL;
    unsigned long idx = strtoul(p, &end, 10);
    if (end == p || *end != ':') {
      continue;
    }
    p = end + 1;
    double depth = g_ascii_strtod(p, NULL);
    if (idx < batch->len && depth >= 0.0) {
      math_entry_t* e = g_ptr_array_index(batch, (guint)idx);
      e->depth_pt     = depth;
    }
  }
}

static bool compile_svg_batch(const char* pdflatex_bin, const char* pdftocairo_bin, const char* cache_dir,
                              const char* user_preamble, GPtrArray* batch) {
  if (batch->len == 0) {
    return true;
  }

  GError* err  = NULL;
  char* tmpdir = g_dir_make_tmp("zathura-math-svg-XXXXXX", &err);
  if (tmpdir == NULL) {
    g_clear_error(&err);
    return false;
  }

  GString* tex = g_string_new(NULL);
  append_preamble(tex, user_preamble);
  g_string_append(tex, "\\newsavebox{\\zmbox}\n\\begin{document}\n");

  for (guint i = 0; i < batch->len; i++) {
    math_entry_t* e = g_ptr_array_index(batch, i);
    if (e->is_display) {
      g_string_append_printf(tex, "\\begin{preview}\n\\[\n%s\n\\]\n\\end{preview}\n", e->tex);
    } else {
      g_string_append_printf(tex,
                             "\\sbox{\\zmbox}{$%s$}\n"
                             "\\typeout{ZMMETRIC:%u:\\the\\dp\\zmbox}\n"
                             "\\begin{preview}\\usebox{\\zmbox}\\end{preview}\n",
                             e->tex, i);
    }
  }
  g_string_append(tex, "\\end{document}\n");

  char* tex_path = g_build_filename(tmpdir, "math.tex", NULL);
  char* pdf_path = g_build_filename(tmpdir, "math.pdf", NULL);
  char* out_arg  = g_strdup_printf("-output-directory=%s", tmpdir);

  bool ok = false;
  if (!g_file_set_contents(tex_path, tex->str, tex->len, NULL)) {
    goto cleanup;
  }

  gchar* latex_argv[] = {
      (gchar*)pdflatex_bin,
      (gchar*)"-no-shell-escape",
      (gchar*)"-interaction=nonstopmode",
      (gchar*)"-halt-on-error",
      out_arg,
      tex_path,
      NULL,
  };
  gchar* latex_out  = NULL;
  gint latex_status = 0;
  if (!g_spawn_sync(tmpdir, latex_argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &latex_out, NULL, &latex_status,
                    NULL) ||
      !g_spawn_check_wait_status(latex_status, NULL)) {
    g_free(latex_out);
    goto cleanup;
  }

  parse_svg_depths(latex_out, batch);
  g_free(latex_out);

  ok = true;
  for (guint i = 0; i < batch->len; i++) {
    math_entry_t* e = g_ptr_array_index(batch, i);
    char* page_str  = g_strdup_printf("%u", i + 1);
    char* svg_name  = g_strdup_printf("eq-%u.svg", i + 1);
    char* svg_path  = g_build_filename(tmpdir, svg_name, NULL);

    gchar* cairo_argv[] = {
        (gchar*)pdftocairo_bin,
        (gchar*)"-svg",
        (gchar*)"-f",
        page_str,
        (gchar*)"-l",
        page_str,
        pdf_path,
        svg_path,
        NULL,
    };
    gint cairo_status = 0;
    bool cairo_ok     = g_spawn_sync(tmpdir, cairo_argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                     NULL, NULL, NULL, NULL, &cairo_status, NULL) &&
                        g_spawn_check_wait_status(cairo_status, NULL);
    if (cairo_ok) {
      gchar* svg_data = NULL;
      gsize svg_len   = 0;
      if (g_file_get_contents(svg_path, &svg_data, &svg_len, NULL) && svg_len > 0) {
        save_svg_to_cache(cache_dir, e, svg_data, svg_len);
        e->format = MATH_FORMAT_SVG;
        g_free(svg_data);
      } else {
        ok = false;
      }
    } else {
      ok = false;
    }

    g_free(svg_path);
    g_free(svg_name);
    g_free(page_str);
  }

cleanup:
  g_free(out_arg);
  g_free(pdf_path);
  g_free(tex_path);
  g_string_free(tex, TRUE);
  markdown_remove_temp_dir(tmpdir);
  g_free(tmpdir);
  return ok;
}

static GArray* parse_dvipng_depths(const char* stdout_str) {
  GArray* depths = g_array_new(FALSE, FALSE, sizeof(int));
  if (stdout_str == NULL) {
    return depths;
  }
  const char* p = stdout_str;
  while ((p = strstr(p, "depth=")) != NULL) {
    p += 6;
    char* end = NULL;
    long val  = strtol(p, &end, 10);
    int depth = (end != p && val >= 0) ? (int)val : 0;
    g_array_append_val(depths, depth);
    p = end;
  }
  return depths;
}

static bool compile_png_batch(const char* latex_bin, const char* dvipng_bin, const char* cache_dir,
                              const char* user_preamble, GPtrArray* batch) {
  if (batch->len == 0) {
    return true;
  }

  GError* err  = NULL;
  char* tmpdir = g_dir_make_tmp("zathura-math-png-XXXXXX", &err);
  if (tmpdir == NULL) {
    g_clear_error(&err);
    return false;
  }

  GString* tex = g_string_new(NULL);
  append_preamble(tex, user_preamble);
  g_string_append(tex, "\\begin{document}\n");

  for (guint i = 0; i < batch->len; i++) {
    math_entry_t* e = g_ptr_array_index(batch, i);
    g_string_append(tex, "\\begin{preview}\n");
    if (e->is_display) {
      g_string_append_printf(tex, "\\[\n%s\n\\]\n", e->tex);
    } else {
      g_string_append_printf(tex, "$%s$\n", e->tex);
    }
    g_string_append(tex, "\\end{preview}\n");
  }
  g_string_append(tex, "\\end{document}\n");

  char* tex_path = g_build_filename(tmpdir, "math.tex", NULL);
  char* dvi_path = g_build_filename(tmpdir, "math.dvi", NULL);
  char* out_arg  = g_strdup_printf("-output-directory=%s", tmpdir);
  char* png_pat  = g_build_filename(tmpdir, "eq-%d.png", NULL);
  char* dpi_str  = g_strdup_printf("%d", (int)MATH_PNG_DPI);

  bool ok = false;
  if (!g_file_set_contents(tex_path, tex->str, tex->len, NULL)) {
    goto cleanup;
  }

  gchar* latex_argv[] = {
      (gchar*)latex_bin,
      (gchar*)"-no-shell-escape",
      (gchar*)"-interaction=nonstopmode",
      (gchar*)"-halt-on-error",
      out_arg,
      tex_path,
      NULL,
  };
  gint latex_status = 0;
  if (!g_spawn_sync(tmpdir, latex_argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                    NULL, NULL, &latex_status, NULL) ||
      !g_spawn_check_wait_status(latex_status, NULL)) {
    goto cleanup;
  }

  gchar* dvipng_argv[] = {
      (gchar*)dvipng_bin,
      (gchar*)"-D",
      dpi_str,
      (gchar*)"-T",
      (gchar*)"tight",
      (gchar*)"-bg",
      (gchar*)"Transparent",
      (gchar*)"--depth",
      (gchar*)"--height",
      (gchar*)"-q",
      (gchar*)"-o",
      png_pat,
      dvi_path,
      NULL,
  };
  gchar* dvipng_out  = NULL;
  gint dvipng_status = 0;
  bool spawn_ok = g_spawn_sync(tmpdir, dvipng_argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &dvipng_out, NULL,
                               &dvipng_status, NULL);
  if (!spawn_ok || !g_spawn_check_wait_status(dvipng_status, NULL)) {
    g_free(dvipng_out);
    goto cleanup;
  }

  GArray* depths = parse_dvipng_depths(dvipng_out);
  g_free(dvipng_out);

  ok = true;
  for (guint i = 0; i < batch->len; i++) {
    math_entry_t* e = g_ptr_array_index(batch, i);
    char* name      = g_strdup_printf("eq-%u.png", i + 1);
    char* png_path  = g_build_filename(tmpdir, name, NULL);
    g_free(name);

    gchar* png_data = NULL;
    gsize png_len   = 0;
    if (g_file_get_contents(png_path, &png_data, &png_len, NULL)) {
      guint32 w = 0, h = 0;
      if (read_png_dimensions((const guchar*)png_data, png_len, &w, &h)) {
        e->width_px  = w;
        e->height_px = h;
        e->depth_px  = (i < depths->len) ? g_array_index(depths, int, i) : 0;
        e->png_b64   = g_base64_encode((const guchar*)png_data, png_len);
        e->format    = MATH_FORMAT_PNG;
        save_png_to_cache(cache_dir, e, (const guchar*)png_data, png_len);
      } else {
        ok = false;
      }
      g_free(png_data);
    } else {
      ok = false;
    }
    g_free(png_path);
  }

  g_array_free(depths, TRUE);

cleanup:
  g_free(dpi_str);
  g_free(png_pat);
  g_free(out_arg);
  g_free(dvi_path);
  g_free(tex_path);
  g_string_free(tex, TRUE);
  markdown_remove_temp_dir(tmpdir);
  g_free(tmpdir);
  return ok;
}

static void render_missing_entries(markdown_math_ctx_t* ctx) {
  char* cache_dir      = markdown_cache_subdir("math");
  char* pdflatex_bin   = g_find_program_in_path("pdflatex");
  char* pdftocairo_bin = g_find_program_in_path("pdftocairo");
  bool prefer_svg      = (pdflatex_bin != NULL && pdftocairo_bin != NULL);

  GPtrArray* missing = g_ptr_array_new();
  for (guint i = 0; i < ctx->entries->len; i++) {
    math_entry_t* e = g_ptr_array_index(ctx->entries, i);
    if (prefer_svg && load_svg_from_cache(cache_dir, e)) {
      continue;
    }
    if (!prefer_svg && load_png_from_cache(cache_dir, e)) {
      continue;
    }
    g_ptr_array_add(missing, e);
  }

  if (missing->len > 0) {
    bool wrote_cache = false;
    if (prefer_svg) {
      if (compile_svg_batch(pdflatex_bin, pdftocairo_bin, cache_dir, ctx->preamble, missing)) {
        wrote_cache = true;
      } else if (missing->len > 1) {
        for (guint i = 0; i < missing->len; i++) {
          math_entry_t* e = g_ptr_array_index(missing, i);
          if (e->format != MATH_FORMAT_NONE) {
            continue;
          }
          GPtrArray* single = g_ptr_array_new();
          g_ptr_array_add(single, e);
          if (compile_svg_batch(pdflatex_bin, pdftocairo_bin, cache_dir, ctx->preamble, single)) {
            wrote_cache = true;
          } else {
            girara_debug("math: failed to render equation (svg): %s", e->tex);
          }
          g_ptr_array_free(single, TRUE);
        }
      }
    } else {
      char* latex_bin  = g_find_program_in_path("latex");
      char* dvipng_bin = g_find_program_in_path("dvipng");
      if (latex_bin != NULL && dvipng_bin != NULL) {
        if (compile_png_batch(latex_bin, dvipng_bin, cache_dir, ctx->preamble, missing)) {
          wrote_cache = true;
        } else if (missing->len > 1) {
          for (guint i = 0; i < missing->len; i++) {
            math_entry_t* e = g_ptr_array_index(missing, i);
            if (e->format != MATH_FORMAT_NONE) {
              continue;
            }
            GPtrArray* single = g_ptr_array_new();
            g_ptr_array_add(single, e);
            if (compile_png_batch(latex_bin, dvipng_bin, cache_dir, ctx->preamble, single)) {
              wrote_cache = true;
            } else {
              girara_debug("math: failed to render equation (png): %s", e->tex);
            }
            g_ptr_array_free(single, TRUE);
          }
        }
      } else {
        girara_debug("math: no TeX renderer found (need pdflatex+pdftocairo or latex+dvipng)");
      }
      g_free(latex_bin);
      g_free(dvipng_bin);
    }

    if (wrote_cache) {
      markdown_cache_prune(cache_dir, MATH_CACHE_MAX_BYTES, MATH_CACHE_MAX_FILES);
    }
  }

  g_free(pdflatex_bin);
  g_free(pdftocairo_bin);
  g_ptr_array_free(missing, TRUE);
  g_free(cache_dir);
}

static char* build_entry_html(const math_entry_t* e) {
  if (e->format == MATH_FORMAT_SVG) {
    char* alt = g_markup_escape_text(e->tex, -1);
    char* res = NULL;
    if (e->is_display) {
      res = g_strdup_printf("<div class=\"math-display\"><img src=\".zm-math/%s.svg\" alt=\"%s\"></div>", e->key_svg,
                            alt);
    } else {
      char d_buf[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_formatd(d_buf, sizeof(d_buf), "%.2f", e->depth_pt);
      res = g_strdup_printf(
          "<img class=\"math-inline\" src=\".zm-math/%s.svg\" style=\"vertical-align:-%spt;\" alt=\"%s\">",
          e->key_svg, d_buf, alt);
    }
    g_free(alt);
    return res;
  }

  if (e->format == MATH_FORMAT_PNG && e->png_b64 != NULL) {
    char* alt = g_markup_escape_text(e->tex, -1);
    char w_buf[G_ASCII_DTOSTR_BUF_SIZE];
    char h_buf[G_ASCII_DTOSTR_BUF_SIZE];
    char d_buf[G_ASCII_DTOSTR_BUF_SIZE];

    double pt_w = (double)e->width_px * 72.0 / MATH_PNG_DPI;
    double pt_h = (double)e->height_px * 72.0 / MATH_PNG_DPI;
    double pt_d = (double)e->depth_px * 72.0 / MATH_PNG_DPI;

    g_ascii_formatd(w_buf, sizeof(w_buf), "%.2f", pt_w);
    g_ascii_formatd(h_buf, sizeof(h_buf), "%.2f", pt_h);
    g_ascii_formatd(d_buf, sizeof(d_buf), "%.2f", pt_d);

    char* res = NULL;
    if (e->is_display) {
      res = g_strdup_printf(
          "<div class=\"math-display\"><img src=\"data:image/png;base64,%s\" style=\"width:%spt;height:%spt;\" "
          "alt=\"%s\"></div>",
          e->png_b64, w_buf, h_buf, alt);
    } else {
      res = g_strdup_printf(
          "<img class=\"math-inline\" src=\"data:image/png;base64,%s\" "
          "style=\"width:%spt;height:%spt;vertical-align:-%spt;\" alt=\"%s\">",
          e->png_b64, w_buf, h_buf, d_buf, alt);
    }

    g_free(alt);
    return res;
  }

  return g_markup_escape_text(e->raw, -1);
}

static bool parse_placeholder_at(const char* s, size_t len, size_t pos, guint* out_idx, size_t* out_ph_len) {
  static const size_t prefix_len = sizeof(MATH_PLACEHOLDER_PREFIX) - 1;
  if (pos + prefix_len + 3 > len) {
    return false;
  }
  if (memcmp(s + pos, MATH_PLACEHOLDER_PREFIX, prefix_len) != 0) {
    return false;
  }
  size_t p = pos + prefix_len;
  if (s[p] != 'D' && s[p] != 'I') {
    return false;
  }
  p++;
  if (!g_ascii_isdigit(s[p])) {
    return false;
  }
  guint idx = 0;
  while (p < len && g_ascii_isdigit(s[p])) {
    idx = idx * 10 + (guint)(s[p] - '0');
    p++;
  }
  if (p >= len || s[p] != 'Z') {
    return false;
  }
  *out_idx    = idx;
  *out_ph_len = (p + 1) - pos;
  return true;
}

char* markdown_math_render_and_restore(const char* html, markdown_math_ctx_t* ctx) {
  if (html == NULL || ctx == NULL || ctx->entries->len == 0) {
    return g_strdup(html != NULL ? html : "");
  }

  render_missing_entries(ctx);

  size_t len   = strlen(html);
  GString* out = g_string_sized_new(len + 1024);

  size_t i = 0;
  while (i < len) {
    if (html[i] == '<' && i + 3 < len && html[i + 1] == 'p' && html[i + 2] == '>') {
      guint idx    = 0;
      size_t phlen = 0;
      if (parse_placeholder_at(html, len, i + 3, &idx, &phlen) && idx < ctx->entries->len &&
          i + 3 + phlen + 4 <= len && memcmp(html + i + 3 + phlen, "</p>", 4) == 0) {
        math_entry_t* e = g_ptr_array_index(ctx->entries, idx);
        if (e->is_display) {
          char* frag = build_entry_html(e);
          g_string_append(out, frag);
          g_free(frag);
          i += 3 + phlen + 4;
          continue;
        }
      }
    }

    if (html[i] == 'Z') {
      guint idx    = 0;
      size_t phlen = 0;
      if (parse_placeholder_at(html, len, i, &idx, &phlen) && idx < ctx->entries->len) {
        math_entry_t* e = g_ptr_array_index(ctx->entries, idx);
        char* frag      = build_entry_html(e);
        g_string_append(out, frag);
        g_free(frag);
        i += phlen;
        continue;
      }
    }

    g_string_append_c(out, html[i++]);
  }

  return g_string_free(out, FALSE);
}

char* markdown_math_restore_plain(const char* text, const markdown_math_ctx_t* ctx) {
  if (text == NULL) {
    return g_strdup("");
  }
  if (ctx == NULL || ctx->entries->len == 0) {
    return g_strdup(text);
  }
  size_t len   = strlen(text);
  GString* out = g_string_sized_new(len);
  size_t i     = 0;
  while (i < len) {
    if (text[i] == 'Z') {
      guint idx    = 0;
      size_t phlen = 0;
      if (parse_placeholder_at(text, len, i, &idx, &phlen) && idx < ctx->entries->len) {
        math_entry_t* e = g_ptr_array_index(ctx->entries, idx);
        g_string_append(out, e->tex);
        i += phlen;
        continue;
      }
    }
    g_string_append_c(out, text[i++]);
  }
  return g_string_free(out, FALSE);
}
