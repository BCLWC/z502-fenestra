/* Z6III C2.01 z63.menu v1/v2 self-declared row registry and event queue.
 * Zero .data/.bss: all mutable state lives in FxZ63FeatureState. */
#include "z63_features.h"
#include "fenestra_memory.h"

#define Z63_MENU2_SUPPORTED_PLACES ( \
    (1u << FX_Z63_MENU_PLACE_CAT_PHOTO) | \
    (1u << FX_Z63_MENU_PLACE_CAT_VIDEO) | \
    (1u << FX_Z63_MENU_PLACE_CAT_FOCUS) | \
    (1u << FX_Z63_MENU_PLACE_CAT_SYSTEM) | \
    (1u << FX_Z63_MENU_PLACE_OWN_PAGE) | \
    (1u << FX_Z63_MENU_PLACE_NATIVE_SETUP) | \
    (1u << FX_Z63_MENU_PLACE_CAT_ASSIST) | \
    (1u << FX_Z63_MENU_PLACE_CAT_DEBUG))

#define Z63_MENU2_LABEL_BYTES (FX_Z63_MENU2_LIST_MAX * FX_Z63_MENU2_LIST_LABEL_UTF16 * 2u)

static int id_eq(const char *a, const char *b) {
    for (uint32_t i = 0u; i < FX_Z63_MENU2_ID_BYTES; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static int place_ok(uint32_t place) {
    return place > 0u && place < 32u && ((Z63_MENU2_SUPPORTED_PLACES >> place) & 1u) != 0u;
}

/* The GUI task looks labels up without the lock and draws from the pointer it got, so a slot keeps text_buf and
 * list_labels intact across reset_slot(). fx_z63_menu_svc_free() releases list_labels after the menu is uninstalled. */
static void reset_slot(FxZ63Menu2Slot *sl) {
    sl->in_use = 0u;
    sl->list_total = 0u;
    atomic_thread_fence(memory_order_release);
    memset(sl, 0, offsetof(FxZ63Menu2Slot, text_buf));
}

static void free_slot(FxZ63Menu2State *m, uint32_t idx) {
    FxZ63Menu2Slot *sl = &m->slots[idx];
    if (sl->gate_code >= Z63_MENU2_GATE_BASE && sl->gate_code < Z63_MENU2_GATE_BASE + 64u)
        m->gate_used &= ~(UINT64_C(1) << (sl->gate_code - Z63_MENU2_GATE_BASE));
    reset_slot(sl);
}

static uint32_t alloc_gate_code(FxZ63Menu2State *m) {
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if (!(m->gate_used & bit)) {
            m->gate_used |= bit;
            return Z63_MENU2_GATE_BASE + i;
        }
    }
    return 0u;
}

void fx_z63_menu_svc_init(FxZ63FeatureState *fs) {
    if (!fs) return;
    memset(&fs->menu2, 0, sizeof(fs->menu2));
}

void fx_z63_menu_svc_free(FxZ63FeatureState *fs) {
    if (!fs) return;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (sl->in_use) free_slot(&fs->menu2, i);
        if (sl->list_labels) fx_port_release(sl->list_labels);
        sl->list_labels = 0;
    }
}

int fx_z63_menu2_lock(FxZ63Menu2State *m, uint32_t spins) {
    for (uint32_t i = 0u; i < spins; ++i) {
        uint32_t zero = 0u;
        if (atomic_compare_exchange_strong_explicit(&m->lock, &zero, 1u,
                memory_order_acquire, memory_order_relaxed))
            return 1;
#ifdef FX_FREESTANDING
        (void)FX_PORT_FN(FX_PORT_TASK_DELAY, int32_t (*)(uint32_t))(1u);
#endif
    }
    return 0;
}

void fx_z63_menu2_unlock(FxZ63Menu2State *m) {
    atomic_store_explicit(&m->lock, 0u, memory_order_release);
}

static int menu2_lock(FxZ63Menu2State *m, uint32_t spins) { return fx_z63_menu2_lock(m, spins); }
static void menu2_unlock(FxZ63Menu2State *m) { fx_z63_menu2_unlock(m); }

void fx_z63_menu2_push_event(FxZ63Menu2Slot *slot, uint32_t event, uint32_t value) {
    if (!slot) return;
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (!fs || !menu2_lock(&fs->menu2, 200u)) return;
    if (slot->in_use) {
        uint32_t pos = (slot->event_head + slot->event_count) % Z63_MENU2_EVENTS;
        if (slot->event_count == Z63_MENU2_EVENTS)
            slot->event_head = (slot->event_head + 1u) % Z63_MENU2_EVENTS;
        else
            ++slot->event_count;
        slot->events[pos].event = event;
        slot->events[pos].value = value;
    }
    menu2_unlock(&fs->menu2);
}

static void insert_sorted(FxZ63Menu2Slot *sl, FxZ63Menu2Slot **out, uint32_t *n, uint32_t cap) {
    uint32_t pos = *n;
    while (pos > 0u && (int32_t)sl->order < (int32_t)out[pos - 1u]->order) {
        if (pos < cap) out[pos] = out[pos - 1u];
        --pos;
    }
    if (pos < cap) out[pos] = sl;
    if (*n < cap) ++(*n);
}

uint32_t fx_z63_menu2_place_slots(FxZ63FeatureState *fs, uint32_t place,
                                  FxZ63Menu2Slot **out, uint32_t cap) {
    if (!fs || !out || !cap) return 0u;
    if (!menu2_lock(&fs->menu2, 200u)) return Z63_MENU2_BUSY;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (sl->in_use && sl->visible && sl->place == place)
            insert_sorted(sl, out, &n, cap);
    }
    menu2_unlock(&fs->menu2);
    return n;
}

uint32_t fx_z63_menu2_own_slots(FxZ63FeatureState *fs, uint32_t owner,
                                FxZ63Menu2Slot **out, uint32_t cap) {
    if (!fs || !out || !cap || !owner) return 0u;
    if (!menu2_lock(&fs->menu2, 200u)) return Z63_MENU2_BUSY;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (sl->in_use && sl->visible && sl->owner == owner &&
            sl->place == FX_Z63_MENU_PLACE_OWN_PAGE)
            insert_sorted(sl, out, &n, cap);
    }
    menu2_unlock(&fs->menu2);
    return n;
}

FxZ63Menu2Slot *fx_z63_menu2_find_by_id(FxZ63FeatureState *fs, const char *id) {
    if (!fs || !id || !id[0]) return 0;
    if (!menu2_lock(&fs->menu2, 200u)) return 0;
    FxZ63Menu2Slot *found = 0;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        if (fs->menu2.slots[i].in_use && id_eq(fs->menu2.slots[i].id, id)) {
            found = &fs->menu2.slots[i];
            break;
        }
    }
    menu2_unlock(&fs->menu2);
    return found;
}

uint32_t fx_z63_menu2_find_by_gate(FxZ63FeatureState *fs, uint32_t gate_code) {
    if (!fs || !gate_code) return 0u;
    if (!menu2_lock(&fs->menu2, 200u)) return 0u;
    uint32_t found = 0u;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        if (fs->menu2.slots[i].in_use && fs->menu2.slots[i].gate_code == gate_code) {
            found = gate_code;
            break;
        }
    }
    menu2_unlock(&fs->menu2);
    return found;
}

static int pick_m2_slot(const FxZ63FeatureState *fs, uint32_t cat_n,
                        uint32_t owner_id, int is_cat_row, int has_other) {
    if (is_cat_row && !has_other && cat_n + (owner_id - 1u) < Z63_MENU2_SLOTS &&
        !fs->menu2.slots[cat_n + (owner_id - 1u)].in_use)
        return (int)(cat_n + (owner_id - 1u));
    uint32_t sec_start = (cat_n * 2u < Z63_MENU2_SLOTS) ? (cat_n * 2u) : cat_n;
    for (uint32_t i = sec_start; i < Z63_MENU2_SLOTS; ++i)
        if (!fs->menu2.slots[i].in_use) return (int)i;
    for (uint32_t i = cat_n; i < sec_start; ++i)
        if (!fs->menu2.slots[i].in_use && !fs->menu2.slot_primary[i]) return (int)i;
    for (uint32_t i = cat_n; i < sec_start; ++i)
        if (!fs->menu2.slots[i].in_use) return (int)i;
    return -1;
}

static FxResult menu2_register(FxZ63FeatureState *fs, FxPlatformOwner *owner, uint64_t token,
                               const FxServiceRequest *q, FxServiceReply *a) {
    if (q->bytes != sizeof(FxZ63Menu2Row)) return FX_ARGUMENT;
    FxZ63Menu2Row row;
    memcpy(&row, q->data, sizeof(row));
    if (row.size != sizeof(FxZ63Menu2Row) || row.version != FX_Z63_MENU2_VERSION ||
        row.reserved || !row.id[0] || !place_ok(row.place) ||
        row.control < FX_Z63_MENU2_CONTROL_TOGGLE || row.control > FX_Z63_MENU2_CONTROL_LIST ||
        row.option_count > FX_Z63_MENU2_OPTIONS)
        return FX_ARGUMENT;
    row.id[FX_Z63_MENU2_ID_BYTES - 1u] = '\0';
    /* Resolve catalog gate code BEFORE acquiring menu2.lock (lookup calls find_by_id/find_by_gate). */
    uint32_t cat_code = fx_z63_gate_lookup_code(fs, row.id);
    if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    uint32_t owner_id = owner ? owner->owner : 0u;
    int is_cat_row = (row.visible && row.place != FX_Z63_MENU_PLACE_OWN_PAGE && owner_id && owner_id <= cat_n);
    int has_other = 0;
    for (uint32_t i = cat_n; i < Z63_MENU2_SLOTS; ++i) {
        if (!fs->menu2.slots[i].in_use) continue;
        if (id_eq(fs->menu2.slots[i].id, row.id)) {
            menu2_unlock(&fs->menu2);
            return FX_STATE;
        }
        if (is_cat_row && fs->menu2.slots[i].owner == owner_id &&
            fs->menu2.slots[i].place != FX_Z63_MENU_PLACE_OWN_PAGE)
            has_other = 1;
    }
    /* Reserve stable 1:1 primary live slot (cat_n + ci) so unloading Plugin A and loading
     * Plugin B can never hijack Plugin A's row on an open category page. */
    int idx = pick_m2_slot(fs, cat_n, owner_id, is_cat_row, has_other);
    if (idx < 0) {
        menu2_unlock(&fs->menu2);
        return FX_BUDGET;
    }
    FxZ63Menu2Slot *sl = &fs->menu2.slots[idx];
    fs->menu2.slot_cat[idx] = 0u;
    fs->menu2.slot_primary[idx] = 0u;
    reset_slot(sl);
    if (sl->list_labels) memset(sl->list_labels, 0, Z63_MENU2_LABEL_BYTES);
    sl->owner = owner_id;
    sl->generation = owner ? owner->generation : 0u;
    sl->token = token;
    sl->place = row.place;
    sl->control = row.control;
    sl->order = (uint32_t)row.order;
    sl->option_count = row.option_count;
    sl->value = row.value;
    sl->visible = row.visible ? 1u : 0u;
    sl->enabled = row.enabled ? 1u : 0u;
    sl->gate_code = cat_code ? cat_code : alloc_gate_code(&fs->menu2);
    memcpy(sl->id, row.id, sizeof(sl->id));
    memcpy(sl->title[0], row.title_zh, sizeof(row.title_zh));
    memcpy(sl->title[1], row.title_en, sizeof(row.title_en));
    memcpy(sl->help[0], row.help_zh, sizeof(row.help_zh));
    memcpy(sl->help[1], row.help_en, sizeof(row.help_en));
    memcpy(sl->options, row.options, sizeof(row.options));
    sl->title[0][FX_Z63_MENU2_TEXT_UTF16 - 1u] = 0u;
    sl->title[1][FX_Z63_MENU2_TEXT_UTF16 - 1u] = 0u;
    sl->in_use = 1u;
    if (is_cat_row) {
        uint32_t ci = owner_id - 1u;
        fs->menu2.slot_cat[idx] = (uint8_t)(ci + 1u);
        fs->menu2.slot_primary[idx] = has_other ? 0u : 1u;
        fs->menu2.slots[ci].visible = 0u;
        fs->menu2.slots[ci].value = 1u;
        atomic_store_explicit(&fs->menu2.cat_state[ci], Z63_CAT_RUNNING, memory_order_release);
        atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    }
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    menu2_unlock(&fs->menu2);
    a->value[0] = (uint64_t)((uint32_t)idx + 1u);
    return FX_OK;
}

static FxZ63Menu2Slot *owned_slot(FxZ63FeatureState *fs, uint32_t handle, uint64_t token) {
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (handle <= cat_n || handle > Z63_MENU2_SLOTS) return 0;
    FxZ63Menu2Slot *sl = &fs->menu2.slots[handle - 1u];
    return (sl->in_use && sl->token == token) ? sl : 0;
}

static FxResult menu2_update(FxZ63FeatureState *fs, uint64_t token,
                             const FxServiceRequest *q) {
    if (q->bytes != sizeof(FxZ63Menu2Update)) return FX_ARGUMENT;
    FxZ63Menu2Update upd;
    memcpy(&upd, q->data, sizeof(upd));
    if (upd.reserved) return FX_ARGUMENT;
    if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
    FxZ63Menu2Slot *sl = owned_slot(fs, upd.handle, token);
    if (!sl) {
        menu2_unlock(&fs->menu2);
        return FX_STALE;
    }
    uint8_t next_vis = upd.visible ? 1u : 0u;
    uint8_t next_en = upd.enabled ? 1u : 0u;
    if (sl->value == upd.value && sl->visible == next_vis && sl->enabled == next_en &&
        !memcmp(sl->options, upd.options, sizeof(sl->options))) {
        menu2_unlock(&fs->menu2);
        return FX_OK;
    }
    sl->value = upd.value;
    sl->visible = next_vis;
    sl->enabled = next_en;
    memcpy(sl->options, upd.options, sizeof(upd.options));
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    menu2_unlock(&fs->menu2);
    return FX_OK;
}

static FxResult menu2_list_set(FxZ63FeatureState *fs, uint64_t token,
                               const FxServiceRequest *q) {
    if (q->bytes != sizeof(FxZ63Menu2ListChunk)) return FX_ARGUMENT;
    FxZ63Menu2ListChunk chunk;
    memcpy(&chunk, q->data, sizeof(chunk));
    if (chunk.reserved || chunk.total > FX_Z63_MENU2_LIST_MAX ||
        chunk.count > FX_Z63_MENU2_LIST_CHUNK ||
        chunk.offset > chunk.total || chunk.count > chunk.total - chunk.offset)
        return FX_ARGUMENT;
    if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
    FxZ63Menu2Slot *sl = owned_slot(fs, chunk.handle, token);
    if (!sl) {
        menu2_unlock(&fs->menu2);
        return FX_STALE;
    }
    if (!chunk.total) {
        /* list_labels stays allocated, see reset_slot(). */
        sl->list_total = 0u;
        sl->list_selected = FX_Z63_MENU2_LIST_NO_SELECTION;
        atomic_thread_fence(memory_order_release);
        menu2_unlock(&fs->menu2);
        return FX_OK;
    }
    if (!sl->list_labels) {
        sl->list_labels = fx_port_alloc_ext(Z63_MENU2_LABEL_BYTES);
        if (!sl->list_labels) {
            menu2_unlock(&fs->menu2);
            return FX_BUDGET;
        }
        memset(sl->list_labels, 0, Z63_MENU2_LABEL_BYTES);
    }
    int changed = sl->list_total != chunk.total || sl->list_selected != chunk.selected;
    for (uint32_t i = 0u; i < chunk.count; ++i) {
        chunk.labels[i][FX_Z63_MENU2_LIST_LABEL_UTF16 - 1u] = 0u;
        if (!memcmp(sl->list_labels[chunk.offset + i], chunk.labels[i], sizeof(chunk.labels[i]))) continue;
        changed = 1;
        memcpy(sl->list_labels[chunk.offset + i], chunk.labels[i], sizeof(chunk.labels[i]));
    }
    atomic_thread_fence(memory_order_release);
    sl->list_total = chunk.total;
    sl->list_selected = chunk.selected;
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    if (changed) atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    menu2_unlock(&fs->menu2);
    return FX_OK;
}

static FxResult menu2_call(FxPortState *s, FxZ63FeatureState *fs, FxPlatformOwner *owner,
                           uint64_t token, uint32_t sub, const FxServiceRequest *q,
                           FxServiceReply *a) {
    if (sub == FX_Z63_MENU2_REGISTER) return menu2_register(fs, owner, token, q, a);
    if (sub == FX_Z63_MENU2_UPDATE) return menu2_update(fs, token, q);
    if (sub == FX_Z63_MENU2_UNREGISTER && q->bytes == 8u) {
        uint32_t handle = 0u;
        memcpy(&handle, q->data, 4u);
        if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
        FxZ63Menu2Slot *sl = owned_slot(fs, handle, token);
        if (!sl) {
            menu2_unlock(&fs->menu2);
            return FX_STALE;
        }
        free_slot(&fs->menu2, handle - 1u);
        atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
        menu2_unlock(&fs->menu2);
        return FX_OK;
    }
    if (sub == FX_Z63_MENU2_PLACE_INFO && q->bytes == 0u) {
        a->value[0] = Z63_MENU2_SUPPORTED_PLACES;
        return FX_OK;
    }
    if (sub == FX_Z63_MENU2_EVENT && q->bytes == 8u) {
        uint32_t handle = 0u;
        memcpy(&handle, q->data, 4u);
        if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
        FxZ63Menu2Slot *sl = owned_slot(fs, handle, token);
        if (!sl) {
            menu2_unlock(&fs->menu2);
            return FX_STALE;
        }
        if (!sl->event_count) {
            menu2_unlock(&fs->menu2);
            return FX_EMPTY;
        }
        FxZ63Menu2Event ev = {handle, sl->events[sl->event_head].event,
                              sl->events[sl->event_head].value, 0u};
        sl->event_head = (sl->event_head + 1u) % Z63_MENU2_EVENTS;
        --sl->event_count;
        menu2_unlock(&fs->menu2);
        memcpy(a->data, &ev, sizeof(ev));
        a->bytes = (uint32_t)sizeof(ev);
        return FX_OK;
    }
    if (sub == FX_Z63_MENU2_LIST_SET) return menu2_list_set(fs, token, q);
    if (sub == FX_Z63_MENU2_LIST_CLEAR && q->bytes == 8u) {
        uint32_t handle = 0u;
        memcpy(&handle, q->data, 4u);
        if (!menu2_lock(&fs->menu2, 200u)) return FX_BUSY;
        FxZ63Menu2Slot *sl = owned_slot(fs, handle, token);
        if (!sl) {
            menu2_unlock(&fs->menu2);
            return FX_STALE;
        }
        /* list_labels stays allocated, see reset_slot(). */
        sl->list_total = 0u;
        sl->list_selected = FX_Z63_MENU2_LIST_NO_SELECTION;
        atomic_thread_fence(memory_order_release);
        menu2_unlock(&fs->menu2);
        return FX_OK;
    }
    if (sub == FX_Z63_MENU2_UNLOAD_SELF && q->bytes == 0u) {
        uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
        if (!s->static_gates || !owner || !owner->owner || owner->owner > cat_n)
            return FX_CAPABILITY;
        fx_z63_catalog_unload_now(s, owner->owner - 1u, 1);
        return FX_OK;
    }
    return FX_ARGUMENT;
}

FxResult fx_z63_menu_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)b;
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (op == FX_RESOURCE_ATTACH) { *cookie = 1u; return FX_OK; }
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        if (fs) {
            /* Core keeps the lease on FX_BUSY and asks again. */
            if (!menu2_lock(&fs->menu2, 500u)) return FX_BUSY;
            uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
            uint32_t detached_owner = owner ? owner->owner : 0u;
            for (uint32_t i = cat_n; i < Z63_MENU2_SLOTS; ++i) {
                if (fs->menu2.slots[i].in_use && fs->menu2.slots[i].token == token) {
                    if (!detached_owner) detached_owner = fs->menu2.slots[i].owner;
                    free_slot(&fs->menu2, i);
                }
            }
            if (detached_owner && detached_owner <= cat_n) {
                uint32_t ci = detached_owner - 1u;
                fs->menu2.slots[ci].visible = 1u;
                fs->menu2.slots[ci].value = 0u;
                if (atomic_load_explicit(&fs->menu2.cat_state[ci], memory_order_acquire) != Z63_CAT_STOPPING)
                    atomic_store_explicit(&fs->menu2.cat_state[ci], Z63_CAT_OFF, memory_order_release);
                atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
                atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
            }
            atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
            menu2_unlock(&fs->menu2);
        }
        *cookie = 0u;
        return FX_OK;
    }
    if (op != FX_RESOURCE_CALL || !q || !a || !*cookie || !fs) return FX_STATE;
    uint32_t cmd = (uint32_t)q->arg[2];
    if ((cmd >> 8) == FX_Z63_MENU2_VERSION)
        return menu2_call(s, fs, owner, token, cmd & 0xffu, q, a);
    /* v1 compatibility stub */
    if (cmd == FX_Z63_MENU_REGISTER && q->bytes == sizeof(FxZ63MenuRegister)) {
        FxZ63MenuRegister req;
        memcpy(&req, q->data, sizeof(req));
        a->value[0] = req.id_code ? req.id_code : 1u;
        return FX_OK;
    }
    if (cmd == FX_Z63_MENU_SHOW || cmd == FX_Z63_MENU_UNREGISTER || cmd == FX_Z63_MENU_DISPATCH)
        return FX_OK;
    return FX_ARGUMENT;
}
