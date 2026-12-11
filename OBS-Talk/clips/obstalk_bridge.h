/* OBS-Talk bridge to CLIPS: plain C interface usable from C++ without the
   CLIPS headers (they clash with the Windows headers on names such as
   TokenType and GetFocus). Environments are opaque pointers. */
#ifndef OBSTALK_BRIDGE_H
#define OBSTALK_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*ot_text_fn)(void *ctx, const char *text);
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
