/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_LATEX_MATH_H
#define MARKDOWN_LATEX_MATH_H

#include <stddef.h>

typedef struct markdown_math_ctx_s markdown_math_ctx_t;

/**
 * Scan Markdown source for LaTeX math spans (\[...\], $$...$$, \(...\), $...$),
 * skipping fenced code blocks and inline code spans. Each math span is replaced
 * by a cmark-safe placeholder token.
 */
char* markdown_math_extract(const char* markdown, size_t length, markdown_math_ctx_t** out_ctx);

/**
 * Render any uncached math expressions (preferring vector SVG via
 * pdflatex + pdftocairo mounted at `.zm-math/`, falling back to PNG via
 * latex + dvipng as base64 data URIs) and replace placeholder tokens in the
 * cmark-generated HTML.
 *
 * Always returns a newly allocated HTML string (free with g_free).
 */
char* markdown_math_render_and_restore(const char* html, markdown_math_ctx_t* ctx);

/**
 * Replace any math placeholder tokens in plain text (such as heading titles)
 * with their original LaTeX source. Returns a newly allocated string.
 */
char* markdown_math_restore_plain(const char* text, const markdown_math_ctx_t* ctx);

/**
 * Free a math context created by markdown_math_extract().
 */
void markdown_math_ctx_free(markdown_math_ctx_t* ctx);

#endif /* MARKDOWN_LATEX_MATH_H */
