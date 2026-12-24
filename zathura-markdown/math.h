/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_MATH_H
#define MARKDOWN_MATH_H

#include <stddef.h>

typedef struct markdown_math_ctx_s markdown_math_ctx_t;

/**
 * Scan Markdown source for LaTeX math spans (\[...\], $$...$$, \(...\), $...$),
 * skipping fenced code blocks and inline code spans. Each math span is replaced
 * by a cmark-safe placeholder token.
 *
 * Returns a newly allocated Markdown string (free with g_free). On success with
 * at least one math span, *out_ctx is set and must be passed to
 * markdown_math_render_and_restore() or markdown_math_ctx_free().
 */
char* markdown_math_extract(const char* markdown, size_t length, markdown_math_ctx_t** out_ctx);

/**
 * Render any uncached math expressions via latex + dvipng (cached under
 * $XDG_CACHE_HOME/zathura-markdown/math/) and replace placeholder tokens in the
 * cmark-generated HTML with base64 PNG <img> tags. Expressions that fail to
 * render fall back to their HTML-escaped original LaTeX source.
 *
 * Always returns a newly allocated HTML string (free with g_free).
 */
char* markdown_math_render_and_restore(const char* html, markdown_math_ctx_t* ctx);

/**
 * Free a math context created by markdown_math_extract().
 */
void markdown_math_ctx_free(markdown_math_ctx_t* ctx);

#endif /* MARKDOWN_MATH_H */
