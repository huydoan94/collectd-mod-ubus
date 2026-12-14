/* SPDX-License-Identifier: MIT */
/* libFuzzer target: the path parser on any input (make fuzz). A path that
 * parses must also join with itself as a leaf and free cleanly; errors
 * must be terminated messages. */
#include "utils/ubus_path/ubus_path.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  char *str = malloc(size + 1);
  char err[64];
  ubus_path_t path, leaf, whole;

  if (str == NULL)
    return 0;
  memcpy(str, data, size);
  str[size] = '\0';

  if (ubus_path_parse(&path, str, err, sizeof(err)) == 0) {
    size_t any = 0;
    for (size_t i = 0; i < path.steps_num; i++)
      any += path.steps[i].kind == UBUS_PATH_ANY;
    if (any != path.wildcards)
      abort();
    if (ubus_path_parse_leaf(&leaf, str, NULL, 0) == 0) {
      if (ubus_path_concat(&whole, &path, &leaf) == 0 &&
          whole.steps_num != path.steps_num + leaf.steps_num)
        abort();
      ubus_path_free(&whole);
      ubus_path_free(&leaf);
    }
  } else if (strnlen(err, sizeof(err)) == sizeof(err)) {
    abort();
  }
  ubus_path_free(&path);
  free(str);
  return 0;
}
