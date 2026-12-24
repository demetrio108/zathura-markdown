/* SPDX-License-Identifier: Zlib */

#include <girara/datastructures.h>
#include <math.h>

#include "plugin.h"

static void build_index(fz_context* ctx, fz_document* document, fz_outline* outline, girara_tree_node_t* root);
static girara_tree_node_t* build_index_from_headings(markdown_document_t* markdown_document);

girara_tree_node_t* markdown_document_index_generate(zathura_document_t* document, void* data, zathura_error_t* error) {
  if (document == NULL || data == NULL) {
    if (error != NULL) {
      *error = ZATHURA_ERROR_INVALID_ARGUMENTS;
    }
    return NULL;
  }

  markdown_document_t* markdown_document = data;
  g_mutex_lock(&markdown_document->mutex);

  /* Prefer headings extracted from the cmark AST for a complete TOC */
  if (markdown_document->headings != NULL && markdown_document->headings->len > 0) {
    girara_tree_node_t* root = build_index_from_headings(markdown_document);
    g_mutex_unlock(&markdown_document->mutex);
    return root;
  }

  /* Fall back to MuPDF outline */
  fz_outline* outline = fz_load_outline(markdown_document->ctx, markdown_document->document);
  if (outline == NULL) {
    g_mutex_unlock(&markdown_document->mutex);
    if (error != NULL) {
      *error = ZATHURA_ERROR_UNKNOWN;
    }
    return NULL;
  }

  girara_tree_node_t* root = girara_node_new(zathura_index_element_new("ROOT"));
  build_index(markdown_document->ctx, markdown_document->document, outline, root);

  fz_drop_outline(markdown_document->ctx, outline);

  g_mutex_unlock(&markdown_document->mutex);
  return root;
}

static girara_tree_node_t* build_index_from_headings(markdown_document_t* markdown_document) {
  girara_tree_node_t* root = girara_node_new(zathura_index_element_new("ROOT"));
  /* Stack of (level, node) for nesting headings H1..H6 */
  girara_tree_node_t* stack_nodes[7] = {root, NULL, NULL, NULL, NULL, NULL, NULL};

  for (guint i = 0; i < markdown_document->headings->len; i++) {
    markdown_heading_t* h = g_ptr_array_index(markdown_document->headings, i);
    if (h->title == NULL || h->title[0] == '\0') {
      continue;
    }

    int level = h->level;
    if (level < 1) {
      level = 1;
    } else if (level > 6) {
      level = 6;
    }

    /* Find closest ancestor heading with strictly smaller level */
    girara_tree_node_t* parent = root;
    for (int l = level - 1; l >= 0; l--) {
      if (stack_nodes[l] != NULL) {
        parent = stack_nodes[l];
        break;
      }
    }

    char* uri                            = g_strdup_printf("#%s", h->anchor);
    float x                              = 0.0f;
    float y                              = 0.0f;
    fz_location location                 = fz_resolve_link(markdown_document->ctx, markdown_document->document, uri, &x, &y);
    int page_num                         = fz_page_number_from_location(markdown_document->ctx, markdown_document->document, location);
    g_free(uri);

    zathura_link_target_t target = {ZATHURA_LINK_DESTINATION_XYZ, NULL, page_num >= 0 ? (unsigned int)page_num : 0, -1, -1, -1, -1, 0};
    if (!isnan(x)) {
      target.left = x;
    }
    if (!isnan(y)) {
      target.top = y;
    }

    zathura_index_element_t* elem = zathura_index_element_new(h->title);
    zathura_rectangle_t rect      = {.x1 = 0, .y1 = 0, .x2 = 0, .y2 = 0};
    elem->link                    = zathura_link_new(ZATHURA_LINK_GOTO_DEST, rect, target);
    if (elem->link == NULL) {
      zathura_index_element_free(elem);
      continue;
    }

    girara_tree_node_t* node = girara_node_append_data(parent, elem);
    stack_nodes[level]       = node;
    for (int l = level + 1; l <= 6; l++) {
      stack_nodes[l] = NULL;
    }
  }

  return root;
}

static void build_index(fz_context* ctx, fz_document* document, fz_outline* outline, girara_tree_node_t* root) {
  if (outline == NULL || root == NULL) {
    return;
  }

  while (outline != NULL) {
    zathura_index_element_t* index_element = zathura_index_element_new(outline->title);
    zathura_link_target_t target           = {ZATHURA_LINK_DESTINATION_UNKNOWN, NULL, 0, -1, -1, -1, -1, 0};
    zathura_link_type_t type               = ZATHURA_LINK_INVALID;
    zathura_rectangle_t rect               = {.x1 = 0, .y1 = 0, .x2 = 0, .y2 = 0};

    if (outline->uri == NULL) {
      type = ZATHURA_LINK_NONE;
    } else if (fz_is_external_link(ctx, outline->uri) == 1) {
      if (strstr(outline->uri, "file://") == outline->uri) {
        type         = ZATHURA_LINK_GOTO_REMOTE;
        target.value = outline->uri;
      } else {
        type         = ZATHURA_LINK_URI;
        target.value = outline->uri;
      }
    } else {
      float x = 0;
      float y = 0;

      fz_location location = fz_resolve_link(ctx, document, outline->uri, &x, &y);

      type                    = ZATHURA_LINK_GOTO_DEST;
      target.destination_type = ZATHURA_LINK_DESTINATION_XYZ;
      target.page_number      = fz_page_number_from_location(ctx, document, location);
      if (!isnan(x)) {
        target.left = x;
      }
      if (!isnan(y)) {
        target.top = y;
      }
      target.zoom = 0.0;
    }

    index_element->link = zathura_link_new(type, rect, target);
    if (index_element->link == NULL) {
      outline = outline->next;
      continue;
    }

    girara_tree_node_t* node = girara_node_append_data(root, index_element);

    if (outline->down != NULL) {
      build_index(ctx, document, outline->down, node);
    }

    outline = outline->next;
  }
}
