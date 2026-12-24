/* SPDX-License-Identifier: Zlib */

#include "frontmatter.h"

#include <string.h>

void markdown_metadata_clear(markdown_metadata_t* meta) {
  if (meta == NULL) {
    return;
  }
  g_clear_pointer(&meta->title, g_free);
  g_clear_pointer(&meta->author, g_free);
  g_clear_pointer(&meta->subject, g_free);
  g_clear_pointer(&meta->keywords, g_free);
  g_clear_pointer(&meta->date, g_free);
}

static char* unquote_and_trim(const char* s, size_t len) {
  while (len > 0 && g_ascii_isspace(s[0])) {
    s++;
    len--;
  }
  while (len > 0 && g_ascii_isspace(s[len - 1])) {
    len--;
  }
  if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') || (s[0] == '\'' && s[len - 1] == '\''))) {
    s++;
    len -= 2;
  }
  return g_strndup(s, len);
}

static char* parse_inline_list(const char* s, size_t len) {
  while (len > 0 && g_ascii_isspace(s[0])) {
    s++;
    len--;
  }
  while (len > 0 && g_ascii_isspace(s[len - 1])) {
    len--;
  }
  if (len >= 2 && s[0] == '[' && s[len - 1] == ']') {
    char* inner  = g_strndup(s + 1, len - 2);
    char** parts = g_strsplit(inner, ",", -1);
    GString* out = g_string_new(NULL);
    for (int i = 0; parts[i] != NULL; i++) {
      char* item = unquote_and_trim(parts[i], strlen(parts[i]));
      if (item[0] != '\0') {
        if (out->len > 0) {
          g_string_append(out, ", ");
        }
        g_string_append(out, item);
      }
      g_free(item);
    }
    g_strfreev(parts);
    g_free(inner);
    return g_string_free(out, FALSE);
  }
  return unquote_and_trim(s, len);
}

static void assign_field(char** target, const char* value) {
  if (target == NULL || value == NULL || value[0] == '\0') {
    return;
  }
  if (*target == NULL) {
    *target = g_strdup(value);
  }
}

static void append_list_item(char** target, const char* value) {
  if (target == NULL || value == NULL || value[0] == '\0') {
    return;
  }
  if (*target == NULL) {
    *target = g_strdup(value);
  } else {
    char* joined = g_strdup_printf("%s, %s", *target, value);
    g_free(*target);
    *target = joined;
  }
}

static char** field_ptr(markdown_metadata_t* meta, const char* key) {
  if (g_ascii_strcasecmp(key, "title") == 0) {
    return &meta->title;
  }
  if (g_ascii_strcasecmp(key, "author") == 0 || g_ascii_strcasecmp(key, "authors") == 0) {
    return &meta->author;
  }
  if (g_ascii_strcasecmp(key, "subject") == 0 || g_ascii_strcasecmp(key, "description") == 0) {
    return &meta->subject;
  }
  if (g_ascii_strcasecmp(key, "keywords") == 0 || g_ascii_strcasecmp(key, "tags") == 0) {
    return &meta->keywords;
  }
  if (g_ascii_strcasecmp(key, "date") == 0) {
    return &meta->date;
  }
  return NULL;
}

const char* markdown_frontmatter_parse(const char* markdown, size_t length, size_t* out_len,
                                       markdown_metadata_t* meta) {
  if (out_len != NULL) {
    *out_len = length;
  }
  if (markdown == NULL || length < 8 || meta == NULL) {
    return markdown;
  }

  /* Must start with "---\n" or "---\r\n" (optional UTF-8 BOM skipped) */
  size_t pos = 0;
  if (length >= 3 && (unsigned char)markdown[0] == 0xEF && (unsigned char)markdown[1] == 0xBB &&
      (unsigned char)markdown[2] == 0xBF) {
    pos = 3;
  }

  if (pos + 4 > length || memcmp(markdown + pos, "---", 3) != 0) {
    return markdown;
  }
  pos += 3;
  if (markdown[pos] == '\r' && pos + 1 < length && markdown[pos + 1] == '\n') {
    pos += 2;
  } else if (markdown[pos] == '\n') {
    pos += 1;
  } else {
    return markdown;
  }

  size_t yaml_start = pos;
  size_t yaml_end   = 0;
  size_t body_start = 0;
  bool found_close  = false;

  while (pos < length) {
    size_t line_start = pos;
    while (pos < length && markdown[pos] != '\n') {
      pos++;
    }
    size_t line_end = pos;
    if (line_end > line_start && markdown[line_end - 1] == '\r') {
      line_end--;
    }
    if (pos < length && markdown[pos] == '\n') {
      pos++;
    }

    size_t line_len = line_end - line_start;
    if (line_len == 3 &&
        (memcmp(markdown + line_start, "---", 3) == 0 || memcmp(markdown + line_start, "...", 3) == 0)) {
      yaml_end    = line_start;
      body_start  = pos;
      found_close = true;
      break;
    }
  }

  if (!found_close) {
    return markdown;
  }

  /* Parse simple top-level key: value pairs and block lists */
  char* yaml    = g_strndup(markdown + yaml_start, yaml_end - yaml_start);
  char** lines  = g_strsplit(yaml, "\n", -1);
  char** active = NULL;

  for (int i = 0; lines[i] != NULL; i++) {
    char* line = lines[i];
    size_t l   = strlen(line);
    if (l > 0 && line[l - 1] == '\r') {
      line[--l] = '\0';
    }
    if (l == 0) {
      continue;
    }

    /* Indented or top-level list item belonging to active key */
    const char* p = line;
    while (*p == ' ' || *p == '\t') {
      p++;
    }
    if (*p == '#' || *p == '\0') {
      continue;
    }
    if (active != NULL && p[0] == '-' && (p[1] == ' ' || p[1] == '\t')) {
      char* item = unquote_and_trim(p + 2, strlen(p + 2));
      append_list_item(active, item);
      g_free(item);
      continue;
    }

    if (line[0] == ' ' || line[0] == '\t') {
      continue;
    }

    const char* colon = strchr(line, ':');
    if (colon == NULL) {
      active = NULL;
      continue;
    }

    char* key = unquote_and_trim(line, (size_t)(colon - line));
    active    = field_ptr(meta, key);
    if (active != NULL) {
      char* val = parse_inline_list(colon + 1, strlen(colon + 1));
      if (val[0] != '\0') {
        assign_field(active, val);
        active = NULL;
      }
      g_free(val);
    }
    g_free(key);
  }

  g_strfreev(lines);
  g_free(yaml);

  if (out_len != NULL) {
    *out_len = length - body_start;
  }
  return markdown + body_start;
}
