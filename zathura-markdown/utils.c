/* SPDX-License-Identifier: Zlib */

#include "utils.h"

#include <glib/gstdio.h>
#include <stdlib.h>
#include <sys/stat.h>

void markdown_page_extract_text(markdown_document_t* markdown_document, markdown_page_t* markdown_page) {
  if (markdown_document == NULL || markdown_document->ctx == NULL || markdown_page == NULL ||
      markdown_page->text == NULL) {
    return;
  }

  fz_device* volatile text_device = NULL;
  fz_try(markdown_document->ctx) {
    fz_stext_options stext_options;
    stext_options.flags = FZ_STEXT_PRESERVE_IMAGES;
    text_device         = fz_new_stext_device(markdown_page->ctx, markdown_page->text, &stext_options);
    fz_run_page(markdown_document->ctx, markdown_page->page, text_device, fz_identity, NULL);
  }
  fz_always(markdown_document->ctx) {
    fz_close_device(markdown_page->ctx, text_device);
    fz_drop_device(markdown_page->ctx, text_device);
  }
  fz_catch(markdown_document->ctx) {
  }
  markdown_page->extracted_text = true;
}

char* markdown_cache_subdir(const char* subdir) {
  const char* base = g_get_user_cache_dir();
  if (base == NULL || base[0] == '\0' || subdir == NULL) {
    return NULL;
  }
  char* dir = g_build_filename(base, "zathura-markdown", subdir, NULL);
  if (g_mkdir_with_parents(dir, 0755) != 0) {
    g_free(dir);
    return NULL;
  }
  return dir;
}

typedef struct {
  char* path;
  guint64 size;
  gint64 mtime;
} cache_file_entry_t;

static void cache_file_entry_free(gpointer data) {
  cache_file_entry_t* e = data;
  if (e != NULL) {
    g_free(e->path);
    g_free(e);
  }
}

static gint cmp_cache_mtime_asc(gconstpointer a, gconstpointer b) {
  const cache_file_entry_t* ea = *(const cache_file_entry_t* const*)a;
  const cache_file_entry_t* eb = *(const cache_file_entry_t* const*)b;
  if (ea->mtime < eb->mtime) {
    return -1;
  }
  if (ea->mtime > eb->mtime) {
    return 1;
  }
  return 0;
}

void markdown_cache_prune(const char* dir_path, guint64 max_bytes, guint max_files) {
  if (dir_path == NULL) {
    return;
  }

  GDir* dir = g_dir_open(dir_path, 0, NULL);
  if (dir == NULL) {
    return;
  }

  GPtrArray* entries = g_ptr_array_new_with_free_func(cache_file_entry_free);
  guint64 total_size = 0;

  const char* name;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char* full = g_build_filename(dir_path, name, NULL);
    GStatBuf st;
    if (g_stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
      cache_file_entry_t* e = g_new0(cache_file_entry_t, 1);
      e->path               = full;
      e->size               = (guint64)(st.st_size > 0 ? st.st_size : 0);
      e->mtime              = (gint64)st.st_mtime;
      total_size += e->size;
      g_ptr_array_add(entries, e);
    } else {
      g_free(full);
    }
  }
  g_dir_close(dir);

  if (total_size > max_bytes || entries->len > max_files) {
    g_ptr_array_sort(entries, cmp_cache_mtime_asc);
    guint remaining = entries->len;
    for (guint i = 0; i < entries->len && (total_size > max_bytes || remaining > max_files); i++) {
      cache_file_entry_t* e = g_ptr_array_index(entries, i);
      if (g_unlink(e->path) == 0) {
        total_size = (total_size >= e->size) ? (total_size - e->size) : 0;
        remaining--;
      }
    }
  }

  g_ptr_array_free(entries, TRUE);
}

char* markdown_config_read_file(const char* filename) {
  const char* base = g_get_user_config_dir();
  if (base == NULL || base[0] == '\0' || filename == NULL) {
    return NULL;
  }
  char* path     = g_build_filename(base, "zathura-markdown", filename, NULL);
  gchar* content = NULL;
  gsize len      = 0;
  if (!g_file_get_contents(path, &content, &len, NULL)) {
    g_free(path);
    return NULL;
  }
  g_free(path);
  return content;
}

void markdown_remove_temp_dir(const char* dir_path) {
  if (dir_path == NULL) {
    return;
  }
  GDir* dir = g_dir_open(dir_path, 0, NULL);
  if (dir != NULL) {
    const char* name;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char* full = g_build_filename(dir_path, name, NULL);
      g_unlink(full);
      g_free(full);
    }
    g_dir_close(dir);
  }
  g_rmdir(dir_path);
}
