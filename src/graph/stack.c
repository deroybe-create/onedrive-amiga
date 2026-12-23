/*
 * stack.c – auf einen größeren Stack umschalten (exec.library StackSwap, V37)
 *
 * Wichtig: Zwischen den beiden StackSwap()-Aufrufen dürfen keine lokalen
 * Variablen dieser Funktion benutzt werden – sie liegen auf dem alten Stack.
 * Deshalb ist hier alles static.
 */
#include <exec/types.h>
#include <exec/tasks.h>
#include <exec/memory.h>
#include <proto/exec.h>

#include "od_stack.h"

static struct StackSwapStruct sss;
static APTR stack_mem;
static int (*stack_fn)(void);
static int stack_ret;

__attribute__((noinline))
int od_with_stack(int (*fn)(void), unsigned long size)
{
    struct Task *me = FindTask(NULL);
    unsigned long cur = (unsigned long)((char *)me->tc_SPUpper - (char *)me->tc_SPLower);

    if (cur >= size)
        return fn();
    stack_mem = AllocVec(size, MEMF_ANY);
    if (!stack_mem)
        return fn();   /* besser als gar nicht starten */

    stack_fn = fn;
    sss.stk_Lower   = stack_mem;
    sss.stk_Upper   = (ULONG)stack_mem + size;
    sss.stk_Pointer = (APTR)sss.stk_Upper;

    StackSwap(&sss);
    stack_ret = stack_fn();
    StackSwap(&sss);

    FreeVec(stack_mem);
    stack_mem = NULL;
    return stack_ret;
}
