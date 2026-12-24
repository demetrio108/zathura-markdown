/* SPDX-License-Identifier: Zlib */

#include <mupdf/fitz.h>

#include <glib-2.0/glib.h>
#include <cmark-gfm.h>
#include <cmark-gfm-core-extensions.h>

#include "blocks.h"
#include "frontmatter.h"
#include "latex_math.h"
#include "plugin.h"
#include "utils.h"
#include <girara/log.h>
#include <girara/utils.h>

/* Default page geometry used to lay out the reflowable HTML document. */
#define MARKDOWN_PAGE_WIDTH 600.0f
#define MARKDOWN_PAGE_HEIGHT 800.0f
#define MARKDOWN_PAGE_EM 11.0f

/* Lay out into a single tall page for continuous scrolling, then trim to the
 * rendered content height. Documents taller than MARKDOWN_SINGLE_PAGE_MAX_HEIGHT
 * fall back to paginated layout to avoid exceeding Cairo's surface size limits. */
#define MARKDOWN_CONTINUOUS_MAX_HEIGHT 100000.0f
#define MARKDOWN_SINGLE_PAGE_MAX_HEIGHT 15000.0f
#define MARKDOWN_PAGE_MIN_HEIGHT 200.0f
#define MARKDOWN_PAGE_BOTTOM_MARGIN (MARKDOWN_PAGE_EM * 2.0f)

/* route mupdf warnings to the girara log instead of raw stderr */
static void mupdf_warning_callback(void* GIRARA_UNUSED(user), const char* message) {
  girara_debug("mupdf: %s", message);
}

/* route mupdf errors to the girara log instead of raw stderr */
static void mupdf_error_callback(void* GIRARA_UNUSED(user), const char* message) {
  girara_error("mupdf: %s", message);
}

/* Convert the markdown source to an HTML fragment using cmark's GitHub
 * Flavored Markdown extensions while extracting headings, highlighting code
 * blocks, and rendering mermaid blocks. Caller frees returned string with free(). */
static char* markdown_to_html(const char* markdown, size_t length, GPtrArray* headings,
                              const markdown_math_ctx_t* math_ctx) {
  static const char* const extension_names[] = {"table", "strikethrough", "autolink", "tagfilter", "tasklist"};
  static gsize extensions_registered         = 0;

  if (g_once_init_enter(&extensions_registered)) {
    cmark_gfm_core_extensions_ensure_registered();
    g_once_init_leave(&extensions_registered, 1);
  }

  const int options       = CMARK_OPT_DEFAULT | CMARK_OPT_UNSAFE | CMARK_OPT_FOOTNOTES;
  cmark_mem* mem          = cmark_get_default_mem_allocator();
  cmark_parser* parser    = cmark_parser_new(options);
  cmark_llist* extensions = NULL;

  if (parser == NULL) {
    return NULL;
  }

  for (size_t i = 0; i < G_N_ELEMENTS(extension_names); i++) {
    cmark_syntax_extension* extension = cmark_find_syntax_extension(extension_names[i]);
    if (extension == NULL) {
      continue;
    }
    cmark_parser_attach_syntax_extension(parser, extension);
    extensions = cmark_llist_append(mem, extensions, extension);
  }

  cmark_parser_feed(parser, markdown, length);
  cmark_node* document = cmark_parser_finish(parser);
  if (document == NULL) {
    cmark_parser_free(parser);
    cmark_llist_free(mem, extensions);
    return NULL;
  }

  markdown_process_ast(document, headings, math_ctx);

  char* html = cmark_render_html(document, options, extensions);

  cmark_node_free(document);
  cmark_parser_free(parser);
  cmark_llist_free(mem, extensions);

  return html;
}

/* Wrap the HTML fragment produced by cmark in a minimal document with default
 * styling plus optional user CSS from $XDG_CONFIG_HOME/zathura-markdown/style.css. */
static char* markdown_wrap_html(const char* body) {
  static const char* header =
      "<!DOCTYPE html>\n"
      "<html>\n<head>\n<meta charset=\"utf-8\">\n<style>\n"
      "body { margin: 1em 1.5em; font-family: serif; line-height: 1.4; }\n"
      "h1, h2, h3, h4, h5, h6 { font-family: sans-serif; }\n"
      "pre, code { font-family: monospace; }\n"
      "pre { background: #f4f4f4; padding: 0.5em; }\n"
      "pre.highlight { background: #f6f8fa; border: 1px solid #e1e4e8; padding: 0.6em; }\n"
      "blockquote { margin-left: 1em; padding-left: 1em; border-left: 3px solid #ccc; color: #555; }\n"
      "img { max-width: 100%; }\n"
      "del { text-decoration: line-through; }\n"
      "table { border-collapse: collapse; }\n"
      "th, td { border: 1px solid #ccc; padding: 0.2em 0.5em; }\n"
      ".math-display { text-align: center; margin: 0.6em 0; }\n"
      ".math-display img { max-width: 100%; height: auto; }\n"
      "img.math-inline { max-width: 100%; height: auto; }\n"
      ".mermaid-diagram { text-align: center; margin: 0.8em 0; }\n"
      ".mermaid-diagram img { max-width: 100%; height: auto; }\n"
      ".mermaid-fallback { background: #f6f8fa; margin: 0.3em 0 0 0; }\n"
      ".callout { margin: 0.8em 0; padding: 0.5em 0.9em; border-left: 4px solid #888; background: #f6f8fa; }\n"
      ".callout-title { font-family: sans-serif; font-weight: bold; margin: 0 0 0.25em 0; }\n"
      ".callout p:last-child { margin-bottom: 0; }\n"
      ".callout-note { border-left-color: #0969da; background: #f0f6fc; }\n"
      ".callout-note .callout-title { color: #0969da; }\n"
      ".callout-tip { border-left-color: #1a7f37; background: #eef9f1; }\n"
      ".callout-tip .callout-title { color: #1a7f37; }\n"
      ".callout-important { border-left-color: #8250df; background: #f5f0ff; }\n"
      ".callout-important .callout-title { color: #8250df; }\n"
      ".callout-warning { border-left-color: #9a6700; background: #fff8e5; }\n"
      ".callout-warning .callout-title { color: #9a6700; }\n"
      ".callout-caution { border-left-color: #cf222e; background: #fff0f0; }\n"
      ".callout-caution .callout-title { color: #cf222e; }\n"
      ".footnotes { margin-top: 1.5em; border-top: 1px solid #ccc; font-size: 0.9em; color: #444; }\n"
      ".footnote-ref { font-size: 0.75em; vertical-align: super; }\n";
  static const char* mid    = "</style>\n</head>\n<body>\n";
  static const char* footer = "\n</body>\n</html>\n";

  char* user_css = markdown_config_read_file("style.css");
  char* result   = NULL;
  if (user_css != NULL) {
    result = g_strconcat(header, user_css, "\n", mid, body, footer, NULL);
    g_free(user_css);
  } else {
    result = g_strconcat(header, mid, body, footer, NULL);
  }
  return result;
}

static void mount_cache_dir(fz_context* ctx, fz_archive* multi, const char* subdir, const char* mount_path) {
  char* path = markdown_cache_subdir(subdir);
  if (path == NULL) {
    return;
  }
  fz_archive* volatile sub = NULL;
  fz_try(ctx) {
    sub = fz_open_directory(ctx, path);
    fz_mount_multi_archive(ctx, multi, sub, mount_path);
  }
  fz_always(ctx) {
    fz_drop_archive(ctx, sub);
  }
  fz_catch(ctx) {
    girara_debug("markdown: failed to mount archive %s -> %s", path, mount_path);
  }
  g_free(path);
}

zathura_error_t markdown_document_open(zathura_document_t* document) {
  zathura_error_t error = ZATHURA_ERROR_OK;
  if (document == NULL) {
    error = ZATHURA_ERROR_INVALID_ARGUMENTS;
    goto error_ret;
  }

  markdown_document_t* markdown_document = calloc(1, sizeof(markdown_document_t));
  if (markdown_document == NULL) {
    error = ZATHURA_ERROR_OUT_OF_MEMORY;
    goto error_ret;
  }

  g_mutex_init(&markdown_document->mutex);
  markdown_document->headings = g_ptr_array_new_with_free_func(markdown_heading_free);

  markdown_document->ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
  if (markdown_document->ctx == NULL) {
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  fz_set_warning_callback(markdown_document->ctx, mupdf_warning_callback, NULL);
  fz_set_error_callback(markdown_document->ctx, mupdf_error_callback, NULL);

  /* read the markdown source from disk */
  const char* path           = zathura_document_get_path(document);
  markdown_document->doc_dir = g_path_get_dirname(path);

  gchar* markdown       = NULL;
  gsize markdown_length = 0;
  if (g_file_get_contents(path, &markdown, &markdown_length, NULL) == FALSE) {
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  /* strip YAML frontmatter and capture metadata */
  size_t body_len      = markdown_length;
  const char* md_body  = markdown_frontmatter_parse(markdown, markdown_length, &body_len, &markdown_document->metadata);

  /* extract LaTeX math spans before cmark parses escapes/emphasis */
  markdown_math_ctx_t* math_ctx = NULL;
  char* preprocessed            = markdown_math_extract(md_body, body_len, &math_ctx);
  g_free(markdown);
  if (preprocessed == NULL) {
    markdown_math_ctx_free(math_ctx);
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  /* convert markdown -> HTML fragment (with headings, syntax highlight, mermaid) */
  char* html_raw = markdown_to_html(preprocessed, strlen(preprocessed), markdown_document->headings, math_ctx);
  g_free(preprocessed);
  if (html_raw == NULL) {
    markdown_math_ctx_free(math_ctx);
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  /* fall back to first H1 heading as document title */
  if (markdown_document->metadata.title == NULL) {
    for (guint i = 0; i < markdown_document->headings->len; i++) {
      markdown_heading_t* h = g_ptr_array_index(markdown_document->headings, i);
      if (h->level == 1 && h->title != NULL && h->title[0] != '\0') {
        markdown_document->metadata.title = g_strdup(h->title);
        break;
      }
    }
  }

  /* style GitHub-style blockquote callouts */
  char* html_callouts = markdown_transform_callouts(html_raw);
  free(html_raw);

  /* render uncached math and restore placeholders */
  char* html_with_math = NULL;
  if (math_ctx != NULL) {
    html_with_math = markdown_math_render_and_restore(html_callouts, math_ctx);
    g_free(html_callouts);
    markdown_math_ctx_free(math_ctx);
    math_ctx = NULL;
    if (html_with_math == NULL) {
      error = ZATHURA_ERROR_UNKNOWN;
      goto error_free;
    }
  } else {
    html_with_math = html_callouts;
  }

  char* html = markdown_wrap_html(html_with_math);
  g_free(html_with_math);

  /* hand the HTML off to mupdf with a multi-archive for local images and caches */
  fz_buffer* volatile buffer  = NULL;
  fz_stream* volatile stream  = NULL;
  fz_archive* volatile multi  = NULL;
  fz_archive* volatile docdir = NULL;
  fz_try(markdown_document->ctx) {
    fz_register_document_handlers(markdown_document->ctx);

    multi = fz_new_multi_archive(markdown_document->ctx);
    if (markdown_document->doc_dir != NULL && g_file_test(markdown_document->doc_dir, G_FILE_TEST_IS_DIR)) {
      docdir = fz_open_directory(markdown_document->ctx, markdown_document->doc_dir);
      fz_mount_multi_archive(markdown_document->ctx, multi, docdir, NULL);
    }
    mount_cache_dir(markdown_document->ctx, multi, "math", ".zm-math");
    mount_cache_dir(markdown_document->ctx, multi, "mermaid", ".zm-mermaid");

    buffer = fz_new_buffer_from_copied_data(markdown_document->ctx, (const unsigned char*)html, strlen(html));
    stream = fz_open_buffer(markdown_document->ctx, buffer);
    /* "text/html" makes mupdf use its lenient HTML5 parser, which handles the
     * HTML that cmark emits without the strict-XHTML syntax warnings. */
    markdown_document->document =
        fz_open_document_with_stream_and_dir(markdown_document->ctx, "text/html", stream, multi);
  }
  fz_always(markdown_document->ctx) {
    fz_drop_stream(markdown_document->ctx, stream);
    fz_drop_buffer(markdown_document->ctx, buffer);
    fz_drop_archive(markdown_document->ctx, docdir);
    fz_drop_archive(markdown_document->ctx, multi);
  }
  fz_catch(markdown_document->ctx) {
    g_free(html);
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }
  g_free(html);

  if (markdown_document->document == NULL) {
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  /* Lay out the reflowable document as a single continuous stream and measure
   * the actual rendered content height via bbox device. */
  fz_page* volatile page0      = NULL;
  fz_device* volatile bbox_dev = NULL;
  fz_rect content_bbox         = fz_empty_rect;
  int volatile page_count      = 0;

  fz_try(markdown_document->ctx) {
    fz_layout_document(markdown_document->ctx, markdown_document->document, MARKDOWN_PAGE_WIDTH,
                       MARKDOWN_CONTINUOUS_MAX_HEIGHT, MARKDOWN_PAGE_EM);
    page_count = fz_count_pages(markdown_document->ctx, markdown_document->document);
    if (page_count == 1) {
      page0    = fz_load_page(markdown_document->ctx, markdown_document->document, 0);
      bbox_dev = fz_new_bbox_device(markdown_document->ctx, &content_bbox);
      fz_run_page(markdown_document->ctx, page0, bbox_dev, fz_identity, NULL);
    }
  }
  fz_always(markdown_document->ctx) {
    if (bbox_dev != NULL) {
      fz_close_device(markdown_document->ctx, bbox_dev);
      fz_drop_device(markdown_document->ctx, bbox_dev);
    }
    if (page0 != NULL) {
      fz_drop_page(markdown_document->ctx, page0);
    }
  }
  fz_catch(markdown_document->ctx) {
    error = ZATHURA_ERROR_UNKNOWN;
    goto error_free;
  }

  float content_height = MARKDOWN_PAGE_MIN_HEIGHT;
  if (page_count == 1 && !fz_is_empty_rect(content_bbox) && !fz_is_infinite_rect(content_bbox)) {
    content_height = content_bbox.y1 + MARKDOWN_PAGE_BOTTOM_MARGIN;
    if (content_height < MARKDOWN_PAGE_MIN_HEIGHT) {
      content_height = MARKDOWN_PAGE_MIN_HEIGHT;
    }
  }

  if (page_count == 1 && content_height <= MARKDOWN_SINGLE_PAGE_MAX_HEIGHT) {
    markdown_document->continuous        = true;
    markdown_document->continuous_width  = MARKDOWN_PAGE_WIDTH;
    markdown_document->continuous_height = content_height;
    zathura_document_set_number_of_pages(document, 1);
  } else {
    fz_try(markdown_document->ctx) {
      fz_layout_document(markdown_document->ctx, markdown_document->document, MARKDOWN_PAGE_WIDTH,
                         MARKDOWN_PAGE_HEIGHT, MARKDOWN_PAGE_EM);
      zathura_document_set_number_of_pages(document,
                                           fz_count_pages(markdown_document->ctx, markdown_document->document));
    }
    fz_catch(markdown_document->ctx) {
      error = ZATHURA_ERROR_UNKNOWN;
      goto error_free;
    }
  }

  zathura_document_set_data(document, markdown_document);

  return ZATHURA_ERROR_OK;

error_free:

  if (markdown_document != NULL) {
    g_mutex_clear(&markdown_document->mutex);
    if (markdown_document->document != NULL) {
      fz_drop_document(markdown_document->ctx, markdown_document->document);
    }
    if (markdown_document->ctx != NULL) {
      fz_drop_context(markdown_document->ctx);
    }
    if (markdown_document->headings != NULL) {
      g_ptr_array_free(markdown_document->headings, TRUE);
    }
    g_free(markdown_document->doc_dir);
    markdown_metadata_clear(&markdown_document->metadata);

    free(markdown_document);
  }

  zathura_document_set_data(document, NULL);

error_ret:

  return error;
}

zathura_error_t markdown_document_free(zathura_document_t* document, void* data) {
  markdown_document_t* markdown_document = data;

  if (document == NULL || markdown_document == NULL) {
    return ZATHURA_ERROR_INVALID_ARGUMENTS;
  }

  g_mutex_lock(&markdown_document->mutex);

  fz_drop_document(markdown_document->ctx, markdown_document->document);
  fz_drop_context(markdown_document->ctx);

  g_mutex_unlock(&markdown_document->mutex);
  g_mutex_clear(&markdown_document->mutex);

  if (markdown_document->headings != NULL) {
    g_ptr_array_free(markdown_document->headings, TRUE);
  }
  g_free(markdown_document->doc_dir);
  markdown_metadata_clear(&markdown_document->metadata);

  free(markdown_document);
  zathura_document_set_data(document, NULL);

  return ZATHURA_ERROR_OK;
}

static void add_info_entry(girara_list_t* list, zathura_document_information_type_t type, const char* value) {
  if (value == NULL || value[0] == '\0') {
    return;
  }
  zathura_document_information_entry_t* entry = zathura_document_information_entry_new(type, value);
  if (entry != NULL) {
    girara_list_append(list, entry);
  }
}

girara_list_t* markdown_document_get_information(zathura_document_t* document, void* data, zathura_error_t* error) {
  if (document == NULL || data == NULL) {
    if (error != NULL) {
      *error = ZATHURA_ERROR_INVALID_ARGUMENTS;
    }
    return NULL;
  }

  markdown_document_t* markdown_document = data;
  girara_list_t* list                    = zathura_document_information_entry_list_new();
  if (list == NULL) {
    if (error != NULL) {
      *error = ZATHURA_ERROR_OUT_OF_MEMORY;
    }
    return NULL;
  }

  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_TITLE, markdown_document->metadata.title);
  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_AUTHOR, markdown_document->metadata.author);
  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_SUBJECT, markdown_document->metadata.subject);
  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_KEYWORDS, markdown_document->metadata.keywords);
  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_CREATION_DATE, markdown_document->metadata.date);
  add_info_entry(list, ZATHURA_DOCUMENT_INFORMATION_FORMAT, "Markdown");

  return list;
}
