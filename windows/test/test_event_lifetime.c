/* Regression checks for cancelling work before a session is reused. */
#include "putty.h"

void modalfatalbox(const char *msg, ...)
{
    fprintf(stderr, "Fatal error: %s\n", msg);
    exit(2);
}

void timer_change_notify(unsigned long next)
{
}

static void increment(void *ctx)
{
    (*(int *)ctx)++;
}

static void tick(void *ctx, unsigned long now)
{
    increment(ctx);
}

static bool check_timers(void)
{
    int slot = 0, other = 0;
    unsigned long next;

    /* Reuse the exact same address while the old timer is pending. */
    unsigned long first = schedule_timer(55, tick, &slot);
    schedule_timer(55, tick, &other);
    expire_timer_context(&slot);
    unsigned long expected = schedule_timer(60000, tick, &slot);
    Sleep(180);
    bool pending = run_timers(first, &next);
    expire_timer_context(&slot);
    expire_timer_context(&other);

    printf("Timer calls after reuse %d, unaffected neighbour %d\n",
           slot, other);
    return !slot && other == 1 && pending && next == expected &&
        !run_timers(expected, &next);
}

static bool check_callbacks(void)
{
    int slot = 0, other = 0;
    struct IdempotentCallback ic = { increment, &slot, false };
    queue_idempotent_callback(&ic);
    queue_toplevel_callback(increment, &other);
    delete_callbacks_for_context(&slot);
    queue_idempotent_callback(&ic);
    queue_idempotent_callback(&ic);
    while (run_toplevel_callbacks())
        continue;

    printf("Callback calls after requeue %d, unaffected neighbour %d\n",
           slot, other);
    return !ic.queued && slot == 1 && other == 1;
}

static bool check_waits(void)
{
    /* More than two GUI wait sets, plus one registration. */
    enum { N = 2 * (MAXIMUM_WAIT_OBJECTS - 1) + 1 };
    HANDLE events[N];
    HandleWait *waits[N];
    int calls[N] = { 0 };

    /* Remove a registration with a live snapshot, then reuse the slot. */
    events[0] = CreateEvent(NULL, false, false, NULL);
    if (!events[0])
        return false;
    HandleWait *original = add_handle_wait(events[0], increment, &calls[0]);
    HandleWaitList *snapshot = get_handle_wait_list();
    delete_handle_wait(original);
    waits[0] = add_handle_wait(events[0], increment, &calls[0]);
    handle_wait_activate(snapshot, 0);
    handle_wait_list_free(snapshot);
    if (calls[0])
        return false;

    for (int i = 1; i < N; i++) {
        events[i] = CreateEvent(NULL, false, false, NULL);
        if (!events[i])
            return false;
        waits[i] = add_handle_wait(events[i], increment, &calls[i]);
    }

    /* Leave the first event ready while all the others are signalled. */
    for (int i = 0; i < N; i++)
        if (!SetEvent(events[i]))
            return false;
    for (int i = 0; i < N; i++)
        if (!handle_wait_gui(0) || !SetEvent(events[0]))
            return false;

    bool ok = true;
    for (int i = 0; i < N; i++) {
        ok &= calls[i] == 1;
        delete_handle_wait(waits[i]);
        CloseHandle(events[i]);
    }
    printf("Wait registrations %d, all activated once: %s\n",
           N, ok ? "yes" : "no");
    return ok;
}

int main(void)
{
    bool ok = check_timers();
    ok &= check_callbacks();
    ok &= check_waits();
    return ok ? 0 : 1;
}
