/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_UTILS_H
#define MARKDOWN_UTILS_H

#include "plugin.h"

/**
 * Extract the text representation of a page if it has not been extracted yet.
 */
void markdown_page_extract_text(markdown_document_t* markdown_document, markdown_page_t* markdown_page);

/**
 * Return a newly allocated path to $XDG_CACHE_HOME/zathura-markdown/<subdir>,
 * creating it if necessary. Free with g_free().
 */
char* markdown_cache_subdir(const char* subdir);

/**
 * Prune oldest files (by modification time) in dir_path so total size stays
 * within max_bytes and file count within max_files.
 */
void markdown_cache_prune(const char* dir_path, guint64 max_bytes, guint max_files);

/**
 * Read $XDG_CONFIG_HOME/zathura-markdown/<filename> if it exists.
 * Returns newly allocated content (free with g_free), or NULL.
 */
char* markdown_config_read_file(const char* filename);

/**
 * Recursively remove a temporary directory and its files.
 */
void markdown_remove_temp_dir(const char* dir_path);

#endif /* MARKDOWN_UTILS_H */
