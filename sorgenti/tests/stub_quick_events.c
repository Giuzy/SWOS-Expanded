/* Isolated CE tests do not link the native match module (expanded_universal_native_match.c): its CAR round-trip only
 * needs a valid empty quick-event tail. Same three entry points as the module, used only by the test builds. */
#include <stdlib.h>
#include <string.h>
char *ExpandedQuickCE_EventsEncode(void)
{
    char *t=(char *)malloc(6u);
    if(t)memcpy(t,"PE01;",6u);
    return t;
}
int ExpandedQuickCE_EventsValidate(const char *text)
{
    return text && !strncmp(text,"PE01;",5) && !text[5];
}
int ExpandedQuickCE_EventsDecode(const char *text)
{
    return ExpandedQuickCE_EventsValidate(text);
}
