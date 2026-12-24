/* SPDX-License-Identifier: Zlib */

#include "blocks.h"
#include "utils.h"

#include <girara/log.h>
#include <glib/gstdio.h>
#include <string.h>

#define BLOCK_CACHE_MAX_BYTES (50ULL * 1024ULL * 1024ULL)
#define BLOCK_CACHE_MAX_FILES 2000U
#define HIGHLIGHT_CACHE_VERSION "pyg-default-v1"
#define MERMAID_CACHE_VERSION "mmdc-png-v1"

void markdown_heading_free(gpointer data) {
  markdown_heading_t* h = data;
  if (h == NULL) {
    return;
  }
  g_free(h->title);
  g_free(h->anchor);
  g_free(h);
}

static void collect_plain_text(cmark_node* node, GString* out) {
  for (cmark_node* child = cmark_node_first_child(node); child != NULL; child = cmark_node_next(child)) {
    cmark_node_type type = cmark_node_get_type(child);
    if (type == CMARK_NODE_TEXT || type == CMARK_NODE_CODE) {
      const char* lit = cmark_node_get_literal(child);
      if (lit != NULL) {
        g_string_append(out, lit);
      }
    } else if (type == CMARK_NODE_SOFTBREAK || type == CMARK_NODE_LINEBREAK) {
      g_string_append_c(out, ' ');
    } else if (type != CMARK_NODE_HTML_INLINE) {
      collect_plain_text(child, out);
    }
  }
}

static char* first_word(const char* info) {
  if (info == NULL) {
    return NULL;
  }
  while (g_ascii_isspace(*info)) {
    info++;
  }
  const char* start = info;
  while (*info != '\0' && !g_ascii_isspace(*info)) {
    info++;
  }
  if (info == start) {
    return NULL;
  }
  /* Reject unusual chars in language identifier */
  for (const char* p = start; p < info; p++) {
    if (!(g_ascii_isalnum(*p) || *p == '_' || *p == '-' || *p == '+' || *p == '#')) {
      return NULL;
    }
  }
  return g_strndup(start, (gsize)(info - start));
}

static char* hash_key(const char* version, const char* lang, const char* code) {
  GChecksum* csum = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(csum, (const guchar*)version, strlen(version));
  g_checksum_update(csum, (const guchar*)"\n", 1);
  if (lang != NULL) {
    g_checksum_update(csum, (const guchar*)lang, strlen(lang));
    g_checksum_update(csum, (const guchar*)"\n", 1);
  }
  g_checksum_update(csum, (const guchar*)code, strlen(code));
  char* key = g_strdup(g_checksum_get_string(csum));
  g_checksum_free(csum);
  return key;
}

static char* highlight_code_html(const char* lang, const char* code, const char* pygmentize_bin,
                                 const char* cache_dir) {
  if (lang == NULL || code == NULL || code[0] == '\0') {
    return NULL;
  }

  char* key       = hash_key(HIGHLIGHT_CACHE_VERSION, lang, code);
  char* fname     = g_strdup_printf("%s.html", key);
  char* cache_p   = (cache_dir != NULL) ? g_build_filename(cache_dir, fname, NULL) : NULL;
  g_free(fname);
  g_free(key);

  gchar* highlighted = NULL;
  if (cache_p != NULL && g_file_get_contents(cache_p, &highlighted, NULL, NULL) && highlighted[0] != '\0') {
    g_free(cache_p);
    return highlighted;
  }
  g_free(highlighted);
  highlighted = NULL;

  if (pygmentize_bin == NULL) {
    g_free(cache_p);
    return NULL;
  }

  char* tmpdir = g_dir_make_tmp("zathura-hl-XXXXXX", NULL);
  if (tmpdir == NULL) {
    g_free(cache_p);
    return NULL;
  }
  char* in_path = g_build_filename(tmpdir, "code.txt", NULL);
  if (g_file_set_contents(in_path, code, -1, NULL)) {
    gchar* argv[] = {
        (gchar*)pygmentize_bin,
        (gchar*)"-l",
        (gchar*)lang,
        (gchar*)"-f",
        (gchar*)"html",
        (gchar*)"-O",
        (gchar*)"noclasses=true,nowrap=true,style=default",
        in_path,
        NULL,
    };
    gchar* out_str = NULL;
    gint status    = 0;
    if (g_spawn_sync(tmpdir, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out_str, NULL, &status, NULL) &&
        g_spawn_check_wait_status(status, NULL) && out_str != NULL && out_str[0] != '\0') {
      highlighted = out_str;
      if (cache_p != NULL) {
        g_file_set_contents(cache_p, highlighted, -1, NULL);
        markdown_cache_prune(cache_dir, BLOCK_CACHE_MAX_BYTES, BLOCK_CACHE_MAX_FILES);
      }
    } else {
      g_free(out_str);
    }
  }

  g_free(in_path);
  markdown_remove_temp_dir(tmpdir);
  g_free(tmpdir);
  g_free(cache_p);
  return highlighted;
}

static char* render_mermaid_key(const char* code, const char* mmdc_bin, const char* cache_dir) {
  if (code == NULL || code[0] == '\0' || cache_dir == NULL) {
    return NULL;
  }

  char* key      = hash_key(MERMAID_CACHE_VERSION, "mermaid", code);
  char* png_name = g_strdup_printf("%s.png", key);
  char* png_path = g_build_filename(cache_dir, png_name, NULL);
  g_free(png_name);

  if (g_file_test(png_path, G_FILE_TEST_IS_REGULAR)) {
    g_free(png_path);
    return key;
  }

  if (mmdc_bin == NULL) {
    g_free(png_path);
    g_free(key);
    return NULL;
  }

  char* tmpdir = g_dir_make_tmp("zathura-mmd-XXXXXX", NULL);
  if (tmpdir == NULL) {
    g_free(png_path);
    g_free(key);
    return NULL;
  }

  char* in_path  = g_build_filename(tmpdir, "diagram.mmd", NULL);
  char* out_path = g_build_filename(tmpdir, "diagram.png", NULL);
  bool ok        = false;

  if (g_file_set_contents(in_path, code, -1, NULL)) {
    gchar* argv[] = {
        (gchar*)mmdc_bin,
        (gchar*)"-i",
        in_path,
        (gchar*)"-o",
        out_path,
        (gchar*)"-b",
        (gchar*)"transparent",
        (gchar*)"-s",
        (gchar*)"2",
        NULL,
    };
    gint status = 0;
    if (g_spawn_sync(tmpdir, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL,
                     NULL, &status, NULL) &&
        g_spawn_check_wait_status(status, NULL)) {
      gchar* png_data = NULL;
      gsize png_len   = 0;
      if (g_file_get_contents(out_path, &png_data, &png_len, NULL) && png_len > 0) {
        ok = (g_file_set_contents(png_path, png_data, png_len, NULL) == TRUE);
        g_free(png_data);
        if (ok) {
          markdown_cache_prune(cache_dir, BLOCK_CACHE_MAX_BYTES, BLOCK_CACHE_MAX_FILES);
        }
      }
    }
  }

  g_free(out_path);
  g_free(in_path);
  markdown_remove_temp_dir(tmpdir);
  g_free(tmpdir);
  g_free(png_path);

  if (!ok) {
    g_free(key);
    return NULL;
  }
  return key;
}

static void replace_with_html_block(cmark_node* node, const char* html) {
  cmark_node* block = cmark_node_new(CMARK_NODE_HTML_BLOCK);
  cmark_node_set_literal(block, html);
  cmark_node_replace(node, block);
  cmark_node_free(node);
}

void markdown_process_ast(cmark_node* root, GPtrArray* headings, const markdown_math_ctx_t* math_ctx) {
  if (root == NULL) {
    return;
  }

  char* pygmentize_bin = g_find_program_in_path("pygmentize");
  char* mmdc_bin       = g_find_program_in_path("mmdc");
  char* hl_cache_dir   = markdown_cache_subdir("highlight");
  char* mmd_cache_dir  = markdown_cache_subdir("mermaid");

  GPtrArray* code_blocks = g_ptr_array_new();
  cmark_iter* iter       = cmark_iter_new(root);
  cmark_event_type ev;

  while ((ev = cmark_iter_next(iter)) != CMARK_EVENT_DONE) {
    if (ev != CMARK_EVENT_ENTER) {
      continue;
    }
    cmark_node* node     = cmark_iter_get_node(iter);
    cmark_node_type type = cmark_node_get_type(node);

    if (type == CMARK_NODE_HEADING && headings != NULL) {
      GString* raw_title = g_string_new(NULL);
      collect_plain_text(node, raw_title);
      char* title = markdown_math_restore_plain(raw_title->str, math_ctx);
      g_string_free(raw_title, TRUE);
      g_strstrip(title);

      char* anchor = g_strdup_printf("zm-h-%u", headings->len);
      int level    = cmark_node_get_heading_level(node);

      markdown_heading_t* h = g_new0(markdown_heading_t, 1);
      h->title              = title;
      h->anchor             = anchor;
      h->level              = level;
      g_ptr_array_add(headings, h);

      /* Prepend inline anchor so fz_resolve_link("#zm-h-N") finds the heading */
      char* tag             = g_strdup_printf("<a id=\"%s\"></a>", anchor);
      cmark_node* anch_node = cmark_node_new(CMARK_NODE_HTML_INLINE);
      cmark_node_set_literal(anch_node, tag);
      g_free(tag);

      cmark_node* first = cmark_node_first_child(node);
      if (first != NULL) {
        cmark_node_insert_before(first, anch_node);
      } else {
        cmark_node_append_child(node, anch_node);
      }
    } else if (type == CMARK_NODE_CODE_BLOCK) {
      g_ptr_array_add(code_blocks, node);
    }
  }
  cmark_iter_free(iter);

  for (guint i = 0; i < code_blocks->len; i++) {
    cmark_node* node = g_ptr_array_index(code_blocks, i);
    const char* info = cmark_node_get_fence_info(node);
    const char* code = cmark_node_get_literal(node);
    char* lang       = first_word(info);
    if (lang == NULL || code == NULL) {
      g_free(lang);
      continue;
    }

    if (g_ascii_strcasecmp(lang, "mermaid") == 0) {
      char* mkey = render_mermaid_key(code, mmdc_bin, mmd_cache_dir);
      if (mkey != NULL) {
        char* html = g_strdup_printf(
            "<div class=\"mermaid-diagram\"><img src=\".zm-mermaid/%s.png\" alt=\"Mermaid diagram\"></div>\n", mkey);
        replace_with_html_block(node, html);
        g_free(html);
        g_free(mkey);
      } else {
        char* escaped = g_markup_escape_text(code, -1);
        char* html    = g_strdup_printf(
            "<div class=\"callout callout-note\"><p class=\"callout-title\">Mermaid diagram</p>"
            "<pre class=\"mermaid-fallback\"><code>%s</code></pre></div>\n",
            escaped);
        replace_with_html_block(node, html);
        g_free(html);
        g_free(escaped);
      }
    } else {
      char* hl = highlight_code_html(lang, code, pygmentize_bin, hl_cache_dir);
      if (hl != NULL) {
        char* esc_lang = g_markup_escape_text(lang, -1);
        char* html     = g_strdup_printf("<pre class=\"highlight\"><code class=\"language-%s\">%s</code></pre>\n",
                                         esc_lang, hl);
        replace_with_html_block(node, html);
        g_free(html);
        g_free(esc_lang);
        g_free(hl);
      }
    }
    g_free(lang);
  }

  g_ptr_array_free(code_blocks, TRUE);
  g_free(pygmentize_bin);
  g_free(mmdc_bin);
  g_free(hl_cache_dir);
  g_free(mmd_cache_dir);
}

typedef struct {
  const char* tag;
  const char* cls;
  const char* label;
} callout_spec_t;

static const callout_spec_t* match_callout(const char* s, size_t len, size_t* out_consume) {
  static const callout_spec_t specs[] = {
      {"[!NOTE]", "note", "Note"},
      {"[!TIP]", "tip", "Tip"},
      {"[!IMPORTANT]", "important", "Important"},
      {"[!WARNING]", "warning", "Warning"},
      {"[!CAUTION]", "caution", "Caution"},
  };

  for (size_t i = 0; i < G_N_ELEMENTS(specs); i++) {
    size_t tlen = strlen(specs[i].tag);
    if (len >= tlen && g_ascii_strncasecmp(s, specs[i].tag, tlen) == 0) {
      size_t p = tlen;
      if (p < len && s[p] != '\n' && s[p] != '\r' && s[p] != ' ' && s[p] != '\t' && s[p] != '<') {
        continue;
      }
      while (p < len && (s[p] == ' ' || s[p] == '\t')) {
        p++;
      }
      if (p < len && s[p] == '\n') {
        p++;
      }
      *out_consume = p;
      return &specs[i];
    }
  }
  return NULL;
}

/* Find the matching </blockquote> starting after the opening <blockquote>. */
static bool find_closing_blockquote(const char* html, size_t len, size_t start, size_t* out_close) {
  int depth = 1;
  size_t p  = start;
  while (p < len) {
    if (html[p] == '<') {
      if (p + 12 <= len && g_ascii_strncasecmp(html + p, "<blockquote>", 12) == 0) {
        depth++;
        p += 12;
        continue;
      }
      if (p + 13 <= len && g_ascii_strncasecmp(html + p, "</blockquote>", 13) == 0) {
        depth--;
        if (depth == 0) {
          *out_close = p;
          return true;
        }
        p += 13;
        continue;
      }
    }
    p++;
  }
  return false;
}

char* markdown_transform_callouts(const char* html) {
  if (html == NULL) {
    return g_strdup("");
  }

  size_t len   = strlen(html);
  GString* out = g_string_sized_new(len + 128);
  size_t i     = 0;

  while (i < len) {
    if (html[i] == '<' && i + 12 <= len && g_ascii_strncasecmp(html + i, "<blockquote>", 12) == 0) {
      size_t inner_start = i + 12;
      size_t p           = inner_start;
      while (p < len && g_ascii_isspace(html[p])) {
        p++;
      }
      if (p + 3 <= len && memcmp(html + p, "<p>", 3) == 0) {
        size_t tag_pos = p + 3;
        size_t consume = 0;
        const callout_spec_t* spec = match_callout(html + tag_pos, len - tag_pos, &consume);
        size_t close_pos           = 0;
        if (spec != NULL && find_closing_blockquote(html, len, inner_start, &close_pos)) {
          g_string_append_printf(out, "<div class=\"callout callout-%s\"><p class=\"callout-title\">%s</p>",
                                 spec->cls, spec->label);
          size_t after = tag_pos + consume;
          if (after + 4 <= close_pos && memcmp(html + after, "</p>", 4) == 0) {
            /* Tag occupied its own line/paragraph; skip empty <p></p> */
            after += 4;
          } else {
            g_string_append(out, "<p>");
          }
          g_string_append_len(out, html + after, close_pos - after);
          g_string_append(out, "</div>");
          i = close_pos + 13;
          continue;
        }
      }
    }

    g_string_append_c(out, html[i++]);
  }

  return g_string_free(out, FALSE);
}
