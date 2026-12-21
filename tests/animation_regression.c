#include <fdk/fdk.h>
#include <math.h>
#include <stdlib.h>
#include <assert.h>

static int calls;
static void complete(double value, bool done, void *user)
{
    assert(done && value == 12 && user == &calls);
    calls++;
}
int main(void)
{
    fdk_curve curve = {0,0,1,1};
    assert(fabs(fdk_curve_sample(curve,.3)-.3)<1e-10);
    assert(fdk_curve_sample(curve,-1)==0 && fdk_curve_sample(curve,1.3)==1);
    fdk_animation a = {0};
    setenv("FDK_REDUCE_MOTION","1",1);
    assert(fdk_animation_start(&a,0,10,500,curve,complete,&calls));
    fdk_animation_cancel(&a);
    fdk_async_poll();
    assert(!calls);
    assert(fdk_animation_start(&a,0,11,500,curve,complete,&calls));
    assert(fdk_animation_start(&a,0,12,500,curve,complete,&calls));
    fdk_async_poll();
    assert(calls==1 && !a.timer);
    return 0;
}
