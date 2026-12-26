/* json_test.c - the control-plane JSON codec (core/json.h).
 *
 *   make json-test && ./json_test
 */
#include "shared/wire/json.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

#define ARENA 128
static JsonVal arena[ARENA];

static JsonVal *parse(const char *text) {
    return json_parse(text, strlen(text), arena, ARENA);
}

int main(void) {
    char buf[512];
    JsonWriter w;

    /* Writer: nested object/array, escaping, numbers. */
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", 12);
    json_str(&w, "method", "playback.seek");
    json_obj_open(&w, "params");
    json_int(&w, "position_ms", 42000);
    json_str(&w, "note", "a\"b\\c\nd");
    json_bool(&w, "ok", 1);
    json_obj_close(&w);
    json_arr_open(&w, "list");
    json_int(&w, NULL, 1);
    json_int(&w, NULL, 2);
    json_arr_close(&w);
    json_null(&w, "none");
    json_obj_close(&w);
    const char *doc = json_done(&w);
    CHECK(doc != NULL);
    CHECK(strstr(doc, "\"id\":12") != NULL);
    CHECK(strstr(doc, "\"position_ms\":42000") != NULL);
    CHECK(strstr(doc, "a\\\"b\\\\c\\nd") != NULL);

    /* Round-trip through the parser. */
    JsonVal *root = json_parse(doc, strlen(doc), arena, ARENA);
    CHECK(root != NULL);
    if (root) {
        CHECK(json_int_or(json_get(root, "id"), -1) == 12);
        char tmp[64];
        CHECK(json_str_to(json_get(root, "method"), tmp, sizeof(tmp)) == 1);
        CHECK(!strcmp(tmp, "playback.seek"));
        const JsonVal *params = json_get(root, "params");
        CHECK(params && params->type == JSON_OBJ);
        CHECK(json_int_or(json_get(params, "position_ms"), -1) == 42000);
        CHECK(json_int_or(json_get(params, "ok"), -1) == 1);
        CHECK(json_str_to(json_get(params, "note"), tmp, sizeof(tmp)) == 1);
        CHECK(!strcmp(tmp, "a\"b\\c\nd"));
        const JsonVal *list = json_get(root, "list");
        CHECK(list && list->type == JSON_ARR);
        CHECK(json_int_or(list ? list->child : NULL, -1) == 1);
        CHECK(json_get(root, "missing") == NULL);
    }

    /* Malformed input is rejected rather than partially accepted. */
    CHECK(parse("{\"a\":1") == NULL);
    CHECK(parse("{\"a\":1}x") == NULL);
    CHECK(parse("[1,2,]") == NULL);
    CHECK(parse("{\"a\" 1}") == NULL);
    CHECK(parse("\"unterminated") == NULL);
    CHECK(parse("{\"a\":\"\\q\"}") == NULL);
    CHECK(parse("") == NULL);
    CHECK(parse("null") != NULL);

    /* Unicode escapes decode to UTF-8. */
    {
        JsonVal *v = parse("\"\\u4e2d\\u6587\"");
        char tmp[16];
        CHECK(v && json_str_to(v, tmp, sizeof(tmp)) == 1);
        CHECK(v && !strcmp(tmp, "\xe4\xb8\xad\xe6\x96\x87"));
    }

    /* Nesting cap: 20 levels of arrays is refused, 8 is fine. */
    {
        char deep[64];
        memset(deep, '[', 20);
        memset(deep + 20, ']', 20);
        CHECK(json_parse(deep, 40, arena, ARENA) == NULL);
        memset(deep, '[', 8);
        memset(deep + 8, ']', 8);
        CHECK(json_parse(deep, 16, arena, ARENA) != NULL);
    }

    /* Writer overflow is reported, not silently truncated. */
    {
        char small[8];
        JsonWriter w2;
        json_init(&w2, small, sizeof(small));
        json_obj_open(&w2, NULL);
        json_str(&w2, "key", "0123456789");
        json_obj_close(&w2);
        CHECK(json_done(&w2) == NULL);
    }

    if (failures) {
        printf("json_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("json_test: OK (writer + parser + malformed + depth + overflow)\n");
    return 0;
}
