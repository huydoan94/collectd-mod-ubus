/* SPDX-License-Identifier: MIT */
/*
 * A ubus object for the host integration test.
 *
 * Usage: fake_object SOCKET OBJECT REPLY_JSON
 *
 * Methods:
 *   get   replies with the JSON object in REPLY_JSON (read on every call);
 *         a numeric argument "n" is echoed back as field "echo".
 *   slow  sleeps for argument "ms" milliseconds (default 1000), then replies
 *         like get; the object answers nothing else meanwhile.
 * Every call is logged to stdout as "call METHOD", so tests can count them.
 */
#include <libubox/blobmsg_json.h>
#include <libubox/uloop.h>
#include <libubus.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static const char *reply_path;
static struct blob_buf reply;

enum { ARG_N, ARG_MS, ARG_MAX };

static const struct blobmsg_policy arg_policy[ARG_MAX] = {
    [ARG_N] = {.name = "n", .type = BLOBMSG_TYPE_INT32},
    [ARG_MS] = {.name = "ms", .type = BLOBMSG_TYPE_INT32},
};

static int send_reply(struct ubus_context *ctx, struct ubus_request_data *req,
                      struct blob_attr *n) {
  blob_buf_init(&reply, 0);
  if (!blobmsg_add_json_from_file(&reply, reply_path)) {
    fprintf(stderr, "fake_object: cannot read %s\n", reply_path);
    return UBUS_STATUS_UNKNOWN_ERROR;
  }
  if (n != NULL)
    blobmsg_add_u32(&reply, "echo", blobmsg_get_u32(n));
  return ubus_send_reply(ctx, req, reply.head);
}

static int method_get(struct ubus_context *ctx, struct ubus_object *obj,
                      struct ubus_request_data *req, const char *method,
                      struct blob_attr *msg) {
  struct blob_attr *tb[ARG_MAX];

  (void)obj;
  printf("call %s\n", method);
  fflush(stdout);
  blobmsg_parse(arg_policy, ARG_MAX, tb, blob_data(msg), blob_len(msg));
  return send_reply(ctx, req, tb[ARG_N]);
}

static int method_slow(struct ubus_context *ctx, struct ubus_object *obj,
                       struct ubus_request_data *req, const char *method,
                       struct blob_attr *msg) {
  struct blob_attr *tb[ARG_MAX];
  long ms = 1000;

  (void)obj;
  printf("call %s\n", method);
  fflush(stdout);
  blobmsg_parse(arg_policy, ARG_MAX, tb, blob_data(msg), blob_len(msg));
  if (tb[ARG_MS] != NULL)
    ms = (long)blobmsg_get_u32(tb[ARG_MS]);
  struct timespec pause = {.tv_sec = ms / 1000,
                           .tv_nsec = (ms % 1000) * 1000000L};
  nanosleep(&pause, NULL);
  return send_reply(ctx, req, tb[ARG_N]);
}

static const struct ubus_method methods[] = {
    UBUS_METHOD("get", method_get, arg_policy),
    UBUS_METHOD("slow", method_slow, arg_policy),
};

static struct ubus_object_type object_type = UBUS_OBJECT_TYPE("fake", methods);

int main(int argc, char **argv) {
  struct ubus_context *ctx;
  struct ubus_object object = {
      .type = &object_type,
      .methods = methods,
      .n_methods = ARRAY_SIZE(methods),
  };

  if (argc != 4) {
    fprintf(stderr, "usage: fake_object SOCKET OBJECT REPLY_JSON\n");
    return 2;
  }
  object.name = argv[2];
  reply_path = argv[3];

  uloop_init();
  ctx = ubus_connect(argv[1]);
  if (ctx == NULL) {
    fprintf(stderr, "fake_object: cannot connect to %s\n", argv[1]);
    return 1;
  }
  ubus_add_uloop(ctx);
  if (ubus_add_object(ctx, &object) != 0) {
    fprintf(stderr, "fake_object: cannot add object %s\n", argv[2]);
    return 1;
  }
  uloop_run();
  ubus_free(ctx);
  uloop_done();
  blob_buf_free(&reply);
  return 0;
}
