/* OBS-Talk bridge to CLIPS: plain C interface usable from C++ without the
   CLIPS headers (they clash with the Windows headers on names such as
   TokenType and GetFocus). Environments are opaque pointers. */
#ifndef OBSTALK_BRIDGE_H
#define OBSTALK_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*ot_text_fn)(void *ctx, const char *text);
/* Sends an obs-websocket request: requestType such as "StartRecord", and
   jsonData (requestData as a JSON object) or NULL. Returns 0 when it was not sent. */
typedef int (*ot_request_fn)(void *ctx, const char *requestType, const char *jsonData);
/* Handler for the CLIPS function (obs-request "Type" ["{json}"]) in every
   environment. Without a handler, obs-request returns FALSE. */
void  ot_set_request_handler(ot_request_fn fn, void *ctx);
/* Runs an OBS-Talk action such as "show-main-window". Returns 0 when it was not done. */
typedef int (*ot_action_fn)(void *ctx, const char *action);
/* Handler for the CLIPS function (app-action "name") in every environment.
   Without a handler, app-action returns FALSE. */
void  ot_set_action_handler(ot_action_fn fn, void *ctx);
/* Changes a video setting of a source: source (OBS input name), setting such as "brightness" (or "all" to reset
   every setting) and action "increase", "decrease" or "reset". Returns 0 when the change was not started. */
typedef int (*ot_video_fn)(void *ctx, const char *source, const char *setting, const char *action);
/* Handler for the CLIPS function (video-adjust "Source" setting action) in every
   environment. Without a handler, video-adjust returns FALSE. */
void  ot_set_video_handler(ot_video_fn fn, void *ctx);
/* CLIPS version, e.g. "6.4.2". */
const char *ot_version(void);
/* Creates an environment. Error and warning text goes to errFn; text the
   rules print to t / stdout goes to outFn. Either may be NULL. */
void *ot_create(ot_text_fn errFn, void *errCtx, ot_text_fn outFn, void *outCtx);
void  ot_destroy(void *env);
/* Loads constructs from text. Returns 0 when CLIPS reported an error. */
int   ot_load(void *env, const char *text);
void  ot_reset(void *env);
/* Asserts a fact such as "(obs recording on)". Returns 0 on failure. */
int   ot_assert(void *env, const char *fact);
/* Retracts every fact whose relation (first symbol or template name) is
   relation, then asserts fact unless it is NULL or empty. Returns 0 when the
   assert failed. */
int   ot_replace_fact(void *env, const char *relation, const char *fact);
/* Calls fn with the value of slot for every fact of deftemplate templateName
   whose slot holds a string or symbol. Returns the number of values. */
int   ot_fact_slot_strings(void *env, const char *templateName, const char *slot, ot_text_fn fn, void *ctx);
/* Runs the agenda (limit -1 = no limit); returns the number of rules fired. */
long long ot_run(void *env, long long limit);
/* Evaluates an expression that returns an integer. Returns 0 on failure. */
int   ot_eval_int(void *env, const char *expr, long long *out);
/* Runs one console command (a function call or a construct such as defrule)
   in env. Everything CLIPS prints, plus the result, goes to outFn.
   Returns 0 when CLIPS reported an error. */
int   ot_command(void *env, const char *cmd, ot_text_fn outFn, void *outCtx);
#ifdef __cplusplus
}
#endif
#endif
