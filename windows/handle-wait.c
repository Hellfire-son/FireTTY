/*
 * handle-wait.c: Manage a collection of HANDLEs to wait for (in a
 * WaitFor{Single,Multiple}Objects sense), each with a callback to be
 * called when it's activated. Tracks the list, and provides an API to
 * event loops that let them get a list of things to wait for and a
 * way to call back to here when one of them does something.
 */

#include "putty.h"

struct HandleWait {
    HANDLE handle;
    handle_wait_callback_fn_t callback;
    void *callback_ctx;
    unsigned refs;                /* registration plus outstanding snapshots */

    int index;                    /* sort key for tree234 */
};

struct HandleWaitListInner {
    HandleWait *hws[MAXIMUM_WAIT_OBJECTS];
    struct HandleWaitList hwl;
};

static int handlewait_cmp(void *av, void *bv)
{
    HandleWait *a = (HandleWait *)av, *b = (HandleWait *)bv;
    if (a->index < b->index)
        return -1;
    if (a->index > b->index)
        return +1;
    return 0;
}

static tree234 *handlewaits_tree_real;

static inline tree234 *ensure_handlewaits_tree_exists(void)
{
    if (!handlewaits_tree_real)
        handlewaits_tree_real = newtree234(handlewait_cmp);
    return handlewaits_tree_real;
}

static int allocate_index(void)
{
    tree234 *t = ensure_handlewaits_tree_exists();
    search234_state st[1];

    search234_start(st, t);
    while (st->element) {
        HandleWait *hw = (HandleWait *)st->element;
        if (st->index < hw->index) {
            /* There are unused index slots to the left of this element */
            search234_step(st, -1);
        } else {
            assert(st->index == hw->index);
            search234_step(st, +1);
        }
    }

    return st->index;
}

HandleWait *add_handle_wait(HANDLE h, handle_wait_callback_fn_t callback,
                            void *callback_ctx)
{
    HandleWait *hw = snew(HandleWait);
    hw->handle = h;
    hw->callback = callback;
    hw->callback_ctx = callback_ctx;
    hw->refs = 1;

    tree234 *t = ensure_handlewaits_tree_exists();
    hw->index = allocate_index();
    HandleWait *added = add234(t, hw);
    assert(added == hw);

    return hw;
}

static void release_handle_wait(HandleWait *hw)
{
    if (--hw->refs == 0)
        sfree(hw);
}

void delete_handle_wait(HandleWait *hw)
{
    tree234 *t = ensure_handlewaits_tree_exists();
    HandleWait *deleted = del234(t, hw);
    assert(deleted == hw);
    hw->callback = NULL;
    release_handle_wait(hw);
}

static void snapshot_waits(struct HandleWaitListInner *snapshot,
                           tree234 *t, int start, int count)
{
    int total = count234(t);
    assert(count <= MAXIMUM_WAIT_OBJECTS && count <= total);
    for (int i = 0; i < count; i++) {
        HandleWait *hw = index234(t, (start + i) % total);
        hw->refs++;
        snapshot->hws[i] = hw;
        snapshot->hwl.handles[i] = hw->handle;
    }
    snapshot->hwl.nhandles = count;
}

static void release_snapshot(struct HandleWaitListInner *snapshot)
{
    for (int i = 0; i < snapshot->hwl.nhandles; i++)
        release_handle_wait(snapshot->hws[i]);
}

HandleWaitList *get_handle_wait_list(void)
{
    tree234 *t = ensure_handlewaits_tree_exists();
    struct HandleWaitListInner *hwli = snew(struct HandleWaitListInner);
    snapshot_waits(hwli, t, 0, count234(t));
    return &hwli->hwl;
}

void handle_wait_activate(HandleWaitList *hwl, int index)
{
    struct HandleWaitListInner *hwli =
        container_of(hwl, struct HandleWaitListInner, hwl);
    assert(0 <= index);
    assert(index < hwli->hwl.nhandles);
    HandleWait *hw = hwli->hws[index];
    if (hw->callback)
        hw->callback(hw->callback_ctx);
}

void handle_wait_list_free(HandleWaitList *hwl)
{
    struct HandleWaitListInner *hwli =
        container_of(hwl, struct HandleWaitListInner, hwl);
    release_snapshot(hwli);
    sfree(hwli);
}

/*
 * Wait for at most one handle or window input. The GUI thread owns all
 * registrations and only calls out after the wait has returned. A callback
 * may remove itself or other registrations, invalidating the snapshot.
 */
bool handle_wait_gui(DWORD timeout)
{
    static int cursor;
    tree234 *t = ensure_handlewaits_tree_exists();
    int total = count234(t), left = total;
    int start = cursor < total ? cursor : 0;
    const int limit = MAXIMUM_WAIT_OBJECTS - 1; /* reserve one for messages */

    /*
     * The common case uses a single wait, including INFINITE at idle.
     * For larger sets, probe complete batches without blocking, then
     * wait briefly on the last one and the message queue. Return to the
     * main loop for the next sweep. Rotate past each signalled handle
     * so a continuously ready one can't starve a later registration.
     */
    if (total > limit && timeout > 16)
        timeout = 16;
    for (;;) {
        struct HandleWaitListInner snapshot;
        int count = min(left, limit);
        snapshot_waits(&snapshot, t, start, count);
        left -= count;
        DWORD result = left ?
            WaitForMultipleObjects(count, snapshot.hwl.handles, false, 0) :
            MsgWaitForMultipleObjects(count, snapshot.hwl.handles, false,
                                      timeout, QS_ALLINPUT);
        if (result == WAIT_FAILED) {
            DWORD error = GetLastError();
            release_snapshot(&snapshot);
            SetLastError(error);
            return false;
        }
        if (result - WAIT_OBJECT_0 < (DWORD)count) {
            int index = result - WAIT_OBJECT_0;
            cursor = (start + index + 1) % total;
            handle_wait_activate(&snapshot.hwl, index);
        }
        release_snapshot(&snapshot);
        if (!left || result != WAIT_TIMEOUT)
            return true;
        start = (start + count) % total;
    }
}
