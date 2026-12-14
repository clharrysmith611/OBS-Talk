/* OBS-Talk bridge to CLIPS. Compiled as C so the CLIPS headers never meet the
   Windows headers used by the C++ side. */
#include <string.h>
#include <ctype.h>
#include "clips.h"
#include "obstalk_bridge.h"

typedef struct
{
   ot_text_fn errFn; void *errCtx;
   ot_text_fn outFn; void *outCtx;
} OtContext;

/* CLIPS functions removed from every environment. (exit) would end OBS-Talk
   at once, without saving anything. To allow one again, delete its line. */
static const char *const kOtBlocked[] =
{
   "exit",
   NULL
};

static ot_request_fn g_otRequestFn = NULL;
static void *g_otRequestCtx = NULL;

void ot_set_request_handler(ot_request_fn fn, void *ctx)
{
   g_otRequestFn = fn;
   g_otRequestCtx = ctx;
}

/* (obs-request "RequestType" ["{json requestData}"]) -> TRUE when sent. */
static void OtObsRequest(Environment *env, UDFContext *context, UDFValue *returnValue)
{
   UDFValue type, data;
   const char *json = NULL;
   bool sent;
   if (! UDFFirstArgument(context, LEXEME_BITS, &type)) return;
   if (UDFHasNextArgument(context))
     {
      if (! UDFNextArgument(context, STRING_BIT, &data)) return;
      json = data.lexemeValue->contents;
     }
   sent = g_otRequestFn && g_otRequestFn(g_otRequestCtx, type.lexemeValue->contents, json) != 0;
   returnValue->lexemeValue = CreateBoolean(env, sent);
}

static ot_action_fn g_otActionFn = NULL;
static void *g_otActionCtx = NULL;

void ot_set_action_handler(ot_action_fn fn, void *ctx)
{
   g_otActionFn = fn;
   g_otActionCtx = ctx;
}

/* (app-action "name") -> TRUE when OBS-Talk accepted the action. */
static void OtAppAction(Environment *env, UDFContext *context, UDFValue *returnValue)
{
   UDFValue action;
   bool done;
   if (! UDFFirstArgument(context, LEXEME_BITS, &action)) return;
   done = g_otActionFn && g_otActionFn(g_otActionCtx, action.lexemeValue->contents) != 0;
   returnValue->lexemeValue = CreateBoolean(env, done);
}

static ot_video_fn g_otVideoFn = NULL;
static void *g_otVideoCtx = NULL;

void ot_set_video_handler(ot_video_fn fn, void *ctx)
{
   g_otVideoFn = fn;
   g_otVideoCtx = ctx;
}

/* (video-adjust "Source" setting increase|decrease|reset) -> TRUE when OBS-Talk started the change. */
static void OtVideoAdjust(Environment *env, UDFContext *context, UDFValue *returnValue)
{
   UDFValue source, setting, action;
   bool done;
   if (! UDFFirstArgument(context, LEXEME_BITS, &source)) return;
   if (! UDFNextArgument(context, LEXEME_BITS, &setting)) return;
   if (! UDFNextArgument(context, LEXEME_BITS, &action)) return;
   done = g_otVideoFn && g_otVideoFn(g_otVideoCtx, source.lexemeValue->contents, setting.lexemeValue->contents,
                                     action.lexemeValue->contents) != 0;
   returnValue->lexemeValue = CreateBoolean(env, done);
}

static bool OtErrQuery(Environment *env, const char *name, void *ctx)
{
   OtContext *c = (OtContext *) ctx;
   return c->errFn && (strcmp(name, STDERR) == 0 || strcmp(name, STDWRN) == 0);
}

static void OtErrWrite(Environment *env, const char *name, const char *str, void *ctx)
{
   OtContext *c = (OtContext *) ctx;
   if (str && c->errFn) c->errFn(c->errCtx, str);
}

static bool OtOutQuery(Environment *env, const char *name, void *ctx)
{
   OtContext *c = (OtContext *) ctx;
   return c->outFn && (strcmp(name, STDOUT) == 0 || strcmp(name, "t") == 0);
}

static void OtOutWrite(Environment *env, const char *name, const char *str, void *ctx)
{
   OtContext *c = (OtContext *) ctx;
   if (str && c->outFn) c->outFn(c->outCtx, str);
}

const char *ot_version(void)
{
   return VERSION_STRING;
}

void *ot_create(ot_text_fn errFn, void *errCtx, ot_text_fn outFn, void *outCtx)
{
   Environment *env = CreateEnvironment();
   OtContext *c;
   size_t i;
   if (! env) return NULL;
   c = (OtContext *) genalloc(env, sizeof(OtContext));
   c->errFn = errFn; c->errCtx = errCtx; c->outFn = outFn; c->outCtx = outCtx;
   AddRouter(env, "obstalk-errors", 40, OtErrQuery, OtErrWrite, NULL, NULL, NULL, c);
   AddRouter(env, "obstalk-output", 30, OtOutQuery, OtOutWrite, NULL, NULL, NULL, c);
   for (i = 0; kOtBlocked[i]; i++)
	  RemoveUDF(env, kOtBlocked[i]);
   AddUDF(env, "obs-request", "b", 1, 2, ";sy;s", OtObsRequest, "OtObsRequest", NULL);
   AddUDF(env, "app-action", "b", 1, 1, "sy", OtAppAction, "OtAppAction", NULL);
   AddUDF(env, "video-adjust", "b", 3, 3, "sy", OtVideoAdjust, "OtVideoAdjust", NULL);
   return env;
}

void ot_destroy(void *env)
{
   if (env) DestroyEnvironment((Environment *) env);
}

int ot_load(void *env, const char *text)
{
   return LoadFromString((Environment *) env, text, SIZE_MAX) ? 1 : 0;
}

void ot_reset(void *env) { Reset((Environment *) env); }

int ot_assert(void *env, const char *fact)
{
   return AssertString((Environment *) env, fact) != NULL;
}

int ot_replace_fact(void *env, const char *relation, const char *fact)
{
   Environment *e = (Environment *) env;
   Fact *f = GetNextFact(e, NULL);
   /* Retracting can retract other facts (logical support), so rescan after each one. */
   while (f)
     {
      if (strcmp(DeftemplateName(FactDeftemplate(f)), relation) == 0)
        {
         Retract(f);
         f = GetNextFact(e, NULL);
        }
      else
        f = GetNextFact(e, f);
     }
   if (! fact || ! *fact) return 1;
   return AssertString(e, fact) != NULL;
}

int ot_fact_slot_strings(void *env, const char *templateName, const char *slot, ot_text_fn fn, void *ctx)
{
   Environment *e = (Environment *) env;
   Fact *f;
   CLIPSValue v;
   int n = 0;
   for (f = GetNextFact(e, NULL); f; f = GetNextFact(e, f))
     {
      if (strcmp(DeftemplateName(FactDeftemplate(f)), templateName) != 0) continue;
      if (GetFactSlot(f, slot, &v) != GSE_NO_ERROR) continue;
      if (v.header->type != STRING_TYPE && v.header->type != SYMBOL_TYPE) continue;
      if (fn) fn(ctx, v.lexemeValue->contents);
      n++;
     }
   return n;
}

long long ot_run(void *env, long long limit) { return Run((Environment *) env, limit); }

int ot_eval_int(void *env, const char *expr, long long *out)
{
   CLIPSValue v;
   if (Eval((Environment *) env, expr, &v) != EE_NO_ERROR || v.header->type != INTEGER_TYPE) return 0;
   *out = v.integerValue->contents;
   return 1;
}

typedef struct
{
   ot_text_fn fn; void *ctx;
} OtOut;

static bool OtConsoleQuery(Environment *env, const char *name, void *ctx)
{
   return strcmp(name, STDOUT) == 0 || strcmp(name, STDERR) == 0 ||
		  strcmp(name, STDWRN) == 0 || strcmp(name, "t") == 0;
}

static void OtConsoleWrite(Environment *env, const char *name, const char *str, void *ctx)
{
   OtOut *o = (OtOut *) ctx;
   if (str && o->fn) o->fn(o->ctx, str);
}

int ot_command(void *env, const char *cmd, ot_text_fn outFn, void *outCtx)
{
   Environment *e = (Environment *) env;
   OtOut o;
   CLIPSValue v;
   int ok;
   const char *p = cmd;
   o.fn = outFn; o.ctx = outCtx;
   /* Higher priority than the other routers, so all output shows in the console. */
   AddRouter(e, "obstalk-console", 50, OtConsoleQuery, OtConsoleWrite, NULL, NULL, NULL, &o);
   while (*p && isspace((unsigned char) *p)) p++;
   if (strncmp(p, "(def", 4) == 0)
	  ok = Build(e, p) == BE_NO_ERROR;
   else
	 {
	  ok = Eval(e, p, &v) == EE_NO_ERROR;
	  if (ok && v.header->type != VOID_TYPE)
		{
		 WriteCLIPSValue(e, STDOUT, &v);
		 WriteString(e, STDOUT, "\n");
		}
	 }
   DeleteRouter(e, "obstalk-console");
   return ok;
}
