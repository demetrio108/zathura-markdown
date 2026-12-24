/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_FRONTMATTER_H
#define MARKDOWN_FRONTMATTER_H

#include "plugin.h"
#include <stddef.h>

/**
 * If the Markdown document begins with a YAML frontmatter block (`---` ... `---`
 * or `...`), parse standard metadata fields (title, author, subject/description,
 * keywords, date) into `meta` and return a pointer into `markdown` right after
 * the closing delimiter (with `*out_len` updated). Otherwise returns `markdown`
 * unchanged.
 *
 * The caller owns any strings stored in `meta` and frees them with
 * markdown_metadata_clear().
 */
const char* markdown_frontmatter_parse(const char* markdown, size_t length, size_t* out_len,
                                       markdown_metadata_t* meta);

void markdown_metadata_clear(markdown_metadata_t* meta);

#endif /* MARKDOWN_FRONTMATTER_H */
