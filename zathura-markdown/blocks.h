/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_BLOCKS_H
#define MARKDOWN_BLOCKS_H

#include <cmark-gfm.h>
#include "latex_math.h"
#include "plugin.h"

/**
 * Free a markdown_heading_t* (for use with GPtrArray free func).
 */
void markdown_heading_free(gpointer data);

/**
 * Walk the parsed cmark AST to:
 *  - Extract headings and prepend `<a id="zm-h-N"></a>` anchors for outline nav
 *  - Syntax-highlight fenced code blocks via cached `pygmentize` (with fallback)
 *  - Render ```mermaid code blocks via cached `mmdc` (with fallback)
 */
void markdown_process_ast(cmark_node* root, GPtrArray* headings, const markdown_math_ctx_t* math_ctx);

/**
 * Transform GitHub-style blockquote callouts (`> [!NOTE]`, `> [!TIP]`,
 * `> [!IMPORTANT]`, `> [!WARNING]`, `> [!CAUTION]`) into styled `<div class="callout ...">`.
 * Always returns a newly allocated string (free with g_free).
 */
char* markdown_transform_callouts(const char* html);

#endif /* MARKDOWN_BLOCKS_H */
