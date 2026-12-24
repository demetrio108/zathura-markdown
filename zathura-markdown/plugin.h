/* SPDX-License-Identifier: Zlib */

#ifndef MARKDOWN_PLUGIN_H
#define MARKDOWN_PLUGIN_H

#include <stdbool.h>
#include <glib-2.0/glib.h>
#include <zathura/plugin-api.h>
#include <mupdf/fitz.h>

#include <cairo.h>

typedef struct {
  char* title;
  char* anchor;
  int level;
} markdown_heading_t;

typedef struct {
  char* title;
  char* author;
  char* subject;
  char* keywords;
  char* date;
} markdown_metadata_t;

typedef struct markdown_document_s {
  fz_context* ctx;         /**< Context */
  fz_document* document;   /**< mupdf document (HTML rendered from markdown) */
  GMutex mutex;
  bool continuous;         /**< True when laid out as a single continuous page */
  float continuous_width;  /**< Width of the continuous page */
  float continuous_height; /**< Trimmed content height of the continuous page */
  char* doc_dir;           /**< Directory containing the markdown file */
  GPtrArray* headings;     /**< Extracted markdown_heading_t* outline entries */
  markdown_metadata_t metadata;
} markdown_document_t;

typedef struct markdown_page_s {
  fz_page* page;       /**< Page */
  fz_context* ctx;     /**< Context */
  fz_stext_page* text; /**< Page text */
  fz_rect bbox;        /**< Bbox */
  bool extracted_text; /**< If text has already been extracted */
} markdown_page_t;

/**
 * Open a markdown document
 *
 * @param document Zathura document
 * @return ZATHURA_ERROR_OK if no error occurred otherwise see
 *   zathura_error_t
 */
zathura_error_t markdown_document_open(zathura_document_t* document);

/**
 * Closes and cleans up the document
 *
 * @param document Zathura document
 * @return ZATHURA_ERROR_OK if no error occurred otherwise see
 *   zathura_error_t
 */
zathura_error_t markdown_document_free(zathura_document_t* document, void* markdown_document);

/**
 * Generates the document index
 *
 * @param document Zathura document
 * @param error Set to an error value (see zathura_error_t) if an
 *   error occurred
 * @return Generated index
 */
girara_tree_node_t* markdown_document_index_generate(zathura_document_t* document, void* markdown_document,
                                                     zathura_error_t* error);

/**
 * Returns document metadata entries
 *
 * @param document Zathura document
 * @param markdown_document Plugin document data
 * @param error Error output
 * @return List of zathura_document_information_entry_t*
 */
girara_list_t* markdown_document_get_information(zathura_document_t* document, void* markdown_document,
                                                 zathura_error_t* error);

/**
 * Initializes the page with the needed values
 *
 * @param page The page object
 * @return ZATHURA_ERROR_OK when no error occurred, otherwise see
 *    zathura_error_t
 */
zathura_error_t markdown_page_init(zathura_page_t* page);

/**
 * Frees a markdown page
 *
 * @param page Page
 * @return ZATHURA_ERROR_OK if no error occurred otherwise see
 *   zathura_error_t
 */
zathura_error_t markdown_page_clear(zathura_page_t* page, void* markdown_page);

/**
 * Searches for a specific text on a page and returns a list of results
 *
 * @param page Page
 * @param text Search item
 * @param error Set to an error value (see zathura_error_t) if an
 *   error occurred
 * @return List of search results if no error occurred otherwise NULL
 */
girara_list_t* markdown_page_search_text(zathura_page_t* page, void* markdown_page, const char* text,
                                         zathura_error_t* error);

/**
 * Returns a list of internal/external links that are shown on the given page
 *
 * @param page Page
 * @param error Set to an error value (see zathura_error_t) if an
 *   error occurred
 * @return List of links or NULL if an error occurred
 */
girara_list_t* markdown_page_links_get(zathura_page_t* page, void* markdown_page, zathura_error_t* error);

/**
 * Get text for selection
 *
 * @param page Page
 * @param rectangle Selection
 * @error Set to an error value (see zathura_error_t) if an error occurred
 * @return The selected text (needs to be deallocated with g_free)
 */
char* markdown_page_get_text(zathura_page_t* page, void* markdown_page, zathura_rectangle_t rectangle,
                             zathura_error_t* error);

/**
 * Gets rectangles of highlighted text
 *
 * @param page Page
 * @param rectangle Selection
 * @param error Set to an error value (see zathura_error_t) if an error occurred
 * @return List of rectangles (needs to be deallocated with girara_list_free)
 */
girara_list_t* markdown_page_get_selection(zathura_page_t* page, void* markdown_page, zathura_rectangle_t rectangle,
                                           zathura_error_t* error);

/**
 * Renders a page onto a cairo object
 *
 * @param page Page
 * @param cairo Cairo object
 * @param printing Set to true if page should be rendered for printing
 * @return ZATHURA_ERROR_OK if no error occurred otherwise see
 *   zathura_error_t
 */
zathura_error_t markdown_page_render_cairo(zathura_page_t* page, void* markdown_page, cairo_t* cairo, bool printing);

#endif // MARKDOWN_PLUGIN_H
