#include "state.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void state_init(state_t *st) {
    memset(st, 0, sizeof(*st));
    st->next_conflict_id = 1;
}

void state_free(state_t *st) {
    free(st->bases);
    free(st->local_only);
    free(st->conflicts);
    free(st->logs);
    memset(st, 0, sizeof(*st));
}

static void add_field(sb_t *out, const char *val) {
    percent_encode(val ? val : "", out);
}

int state_save(state_t *st, const char *path) {
    sb_t out; sb_init(&out);
    for (int i = 0; i < st->n_bases; i++) {
        base_entry_t *b = &st->bases[i];
        sb_puts(&out, "base|"); add_field(&out, b->source); sb_puts(&out, "|");
        sb_puts(&out, b->title_id); sb_puts(&out, "|");
        sb_puts(&out, b->snapshot_id); sb_printf(&out, "|%lld\n", b->updated_at);
    }
    for (int i = 0; i < st->n_local_only; i++) {
        sb_printf(&out, "local_only|%s|", st->local_only[i].snapshot_id);
        add_field(&out, st->local_only[i].reason);
        sb_puts(&out, "\n");
    }
    for (int i = 0; i < st->n_conflicts; i++) {
        conflict_entry_t *c = &st->conflicts[i];
        sb_printf(&out, "conflict|%d|", c->id);
        add_field(&out, c->source); sb_puts(&out, "|");
        sb_puts(&out, c->title_id); sb_puts(&out, "|");
        sb_puts(&out, c->local_snapshot_id); sb_puts(&out, "|");
        sb_puts(&out, c->remote_snapshot_id); sb_puts(&out, "|");
        add_field(&out, c->policy); sb_printf(&out, "|%lld\n", c->created_at);
    }
    for (int i = 0; i < st->n_logs; i++) {
        log_entry_t *l = &st->logs[i];
        sb_printf(&out, "log|%lld|", l->ts);
        add_field(&out, l->action); sb_puts(&out, "|");
        add_field(&out, l->source); sb_puts(&out, "|");
        sb_puts(&out, l->title_id); sb_puts(&out, "|");
        add_field(&out, l->detail);
        sb_puts(&out, "\n");
    }
    sb_printf(&out, "meta|last_sync|%lld\n", st->last_sync);
    sb_printf(&out, "meta|next_conflict_id|%d\n", st->next_conflict_id);
    int r = write_file_atomic(path, out.data ? out.data : "", out.len, 0600);
    sb_free(&out);
    return r;
}

static void split_pipe(char *line, char **fields, int max_fields, int *count) {
    int n = 0;
    char *p = line;
    while (n < max_fields) {
        fields[n++] = p;
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = 0;
        p = bar + 1;
    }
    *count = n;
}

int state_load(state_t *st, const char *path) {
    state_init(st);
    bytebuf_t buf;
    bytebuf_init(&buf);
    if (read_file(path, &buf) != 0) { bytebuf_free(&buf); return 0; }
    char *text = (char *)buf.data;
    char *saveptr = NULL;
    for (char *line = strtok_r(text, "\n", &saveptr); line; line = strtok_r(NULL, "\n", &saveptr)) {
        if (!line[0]) continue;
        char *f[8]; int n = 0;
        split_pipe(line, f, 8, &n);
        if (strcmp(f[0], "base") == 0 && n >= 5) {
            if (st->n_bases >= st->cap_bases) {
                st->cap_bases = st->cap_bases ? st->cap_bases * 2 : 16;
                st->bases = xrealloc(st->bases, (size_t)st->cap_bases * sizeof(base_entry_t));
            }
            base_entry_t *b = &st->bases[st->n_bases++];
            memset(b, 0, sizeof(*b));
            percent_decode(f[1], b->source, sizeof(b->source));
            snprintf(b->title_id, sizeof(b->title_id), "%s", f[2]);
            snprintf(b->snapshot_id, sizeof(b->snapshot_id), "%s", f[3]);
            b->updated_at = atoll(f[4]);
        } else if (strcmp(f[0], "local_only") == 0 && n >= 3) {
            if (st->n_local_only >= st->cap_local_only) {
                st->cap_local_only = st->cap_local_only ? st->cap_local_only * 2 : 8;
                st->local_only = xrealloc(st->local_only, (size_t)st->cap_local_only * sizeof(local_only_entry_t));
            }
            local_only_entry_t *l = &st->local_only[st->n_local_only++];
            memset(l, 0, sizeof(*l));
            snprintf(l->snapshot_id, sizeof(l->snapshot_id), "%s", f[1]);
            percent_decode(f[2], l->reason, sizeof(l->reason));
        } else if (strcmp(f[0], "conflict") == 0 && n >= 8) {
            if (st->n_conflicts >= st->cap_conflicts) {
                st->cap_conflicts = st->cap_conflicts ? st->cap_conflicts * 2 : 4;
                st->conflicts = xrealloc(st->conflicts, (size_t)st->cap_conflicts * sizeof(conflict_entry_t));
            }
            conflict_entry_t *c = &st->conflicts[st->n_conflicts++];
            memset(c, 0, sizeof(*c));
            c->id = atoi(f[1]);
            if (c->id >= st->next_conflict_id) st->next_conflict_id = c->id + 1;
            percent_decode(f[2], c->source, sizeof(c->source));
            snprintf(c->title_id, sizeof(c->title_id), "%s", f[3]);
            snprintf(c->local_snapshot_id, sizeof(c->local_snapshot_id), "%s", f[4]);
            snprintf(c->remote_snapshot_id, sizeof(c->remote_snapshot_id), "%s", f[5]);
            percent_decode(f[6], c->policy, sizeof(c->policy));
            c->created_at = atoll(f[7]);
        } else if (strcmp(f[0], "log") == 0 && n >= 6) {
            if (st->n_logs >= st->cap_logs) {
                st->cap_logs = st->cap_logs ? st->cap_logs * 2 : 64;
                st->logs = xrealloc(st->logs, (size_t)st->cap_logs * sizeof(log_entry_t));
            }
            log_entry_t *l = &st->logs[st->n_logs++];
            memset(l, 0, sizeof(*l));
            l->ts = atoll(f[1]);
            percent_decode(f[2], l->action, sizeof(l->action));
            percent_decode(f[3], l->source, sizeof(l->source));
            snprintf(l->title_id, sizeof(l->title_id), "%s", f[4]);
            percent_decode(f[5], l->detail, sizeof(l->detail));
        } else if (strcmp(f[0], "meta") == 0 && n >= 3) {
            if (strcmp(f[1], "last_sync") == 0) st->last_sync = atoll(f[2]);
            else if (strcmp(f[1], "next_conflict_id") == 0) {
                int v = atoi(f[2]);
                if (v > st->next_conflict_id) st->next_conflict_id = v;
            }
        }
    }
    bytebuf_free(&buf);
    /* garde un journal borne */
    if (st->n_logs > 500) {
        memmove(st->logs, st->logs + (st->n_logs - 500), 500 * sizeof(log_entry_t));
        st->n_logs = 500;
    }
    return 0;
}

const char *state_get_base(state_t *st, const char *source, const char *title_id) {
    for (int i = 0; i < st->n_bases; i++) {
        if (strcmp(st->bases[i].source, source) == 0 && strcmp(st->bases[i].title_id, title_id) == 0)
            return st->bases[i].snapshot_id;
    }
    return NULL;
}

void state_set_base(state_t *st, const char *source, const char *title_id, const char *snapshot_id) {
    for (int i = 0; i < st->n_bases; i++) {
        if (strcmp(st->bases[i].source, source) == 0 && strcmp(st->bases[i].title_id, title_id) == 0) {
            snprintf(st->bases[i].snapshot_id, sizeof(st->bases[i].snapshot_id), "%s", snapshot_id);
            st->bases[i].updated_at = now_sec();
            return;
        }
    }
    if (st->n_bases >= st->cap_bases) {
        st->cap_bases = st->cap_bases ? st->cap_bases * 2 : 16;
        st->bases = xrealloc(st->bases, (size_t)st->cap_bases * sizeof(base_entry_t));
    }
    base_entry_t *b = &st->bases[st->n_bases++];
    memset(b, 0, sizeof(*b));
    snprintf(b->source, sizeof(b->source), "%s", source);
    snprintf(b->title_id, sizeof(b->title_id), "%s", title_id);
    snprintf(b->snapshot_id, sizeof(b->snapshot_id), "%s", snapshot_id);
    b->updated_at = now_sec();
}

void state_clear_base(state_t *st, const char *source, const char *title_id) {
    for (int i = 0; i < st->n_bases; i++) {
        if (strcmp(st->bases[i].source, source) == 0 && strcmp(st->bases[i].title_id, title_id) == 0) {
            for (int j = i; j + 1 < st->n_bases; j++) st->bases[j] = st->bases[j + 1];
            st->n_bases--;
            return;
        }
    }
}

int state_is_local_only(state_t *st, const char *snapshot_id) {
    for (int i = 0; i < st->n_local_only; i++) {
        if (strcmp(st->local_only[i].snapshot_id, snapshot_id) == 0) return 1;
    }
    return 0;
}

void state_mark_local_only(state_t *st, const char *snapshot_id, const char *reason) {
    if (state_is_local_only(st, snapshot_id)) return;
    if (st->n_local_only >= st->cap_local_only) {
        st->cap_local_only = st->cap_local_only ? st->cap_local_only * 2 : 8;
        st->local_only = xrealloc(st->local_only, (size_t)st->cap_local_only * sizeof(local_only_entry_t));
    }
    local_only_entry_t *l = &st->local_only[st->n_local_only++];
    memset(l, 0, sizeof(*l));
    snprintf(l->snapshot_id, sizeof(l->snapshot_id), "%s", snapshot_id);
    snprintf(l->reason, sizeof(l->reason), "%s", reason);
}

void state_unmark_local_only(state_t *st, const char *snapshot_id) {
    for (int i = 0; i < st->n_local_only; i++) {
        if (strcmp(st->local_only[i].snapshot_id, snapshot_id) == 0) {
            for (int j = i; j + 1 < st->n_local_only; j++) st->local_only[j] = st->local_only[j + 1];
            st->n_local_only--;
            return;
        }
    }
}

int state_upsert_conflict(state_t *st, const char *source, const char *title_id,
                          const char *local_sid, const char *remote_sid, const char *policy) {
    for (int i = 0; i < st->n_conflicts; i++) {
        if (strcmp(st->conflicts[i].source, source) == 0 && strcmp(st->conflicts[i].title_id, title_id) == 0) {
            snprintf(st->conflicts[i].local_snapshot_id, sizeof(st->conflicts[i].local_snapshot_id), "%s", local_sid);
            snprintf(st->conflicts[i].remote_snapshot_id, sizeof(st->conflicts[i].remote_snapshot_id), "%s", remote_sid);
            snprintf(st->conflicts[i].policy, sizeof(st->conflicts[i].policy), "%s", policy);
            st->conflicts[i].created_at = now_sec();
            return st->conflicts[i].id;
        }
    }
    if (st->n_conflicts >= st->cap_conflicts) {
        st->cap_conflicts = st->cap_conflicts ? st->cap_conflicts * 2 : 4;
        st->conflicts = xrealloc(st->conflicts, (size_t)st->cap_conflicts * sizeof(conflict_entry_t));
    }
    conflict_entry_t *c = &st->conflicts[st->n_conflicts++];
    memset(c, 0, sizeof(*c));
    c->id = st->next_conflict_id++;
    snprintf(c->source, sizeof(c->source), "%s", source);
    snprintf(c->title_id, sizeof(c->title_id), "%s", title_id);
    snprintf(c->local_snapshot_id, sizeof(c->local_snapshot_id), "%s", local_sid);
    snprintf(c->remote_snapshot_id, sizeof(c->remote_snapshot_id), "%s", remote_sid);
    snprintf(c->policy, sizeof(c->policy), "%s", policy);
    c->created_at = now_sec();
    return c->id;
}

int state_resolve_conflicts(state_t *st, const char *source, const char *title_id) {
    int removed = 0;
    for (int i = 0; i < st->n_conflicts; ) {
        if ((!source || strcmp(st->conflicts[i].source, source) == 0) &&
            strcmp(st->conflicts[i].title_id, title_id) == 0) {
            for (int j = i; j + 1 < st->n_conflicts; j++) st->conflicts[j] = st->conflicts[j + 1];
            st->n_conflicts--;
            removed++;
        } else i++;
    }
    return removed;
}

void state_add_log(state_t *st, const char *action, const char *source, const char *title_id, const char *detail) {
    if (st->n_logs >= 500) {
        memmove(st->logs, st->logs + 1, 499 * sizeof(log_entry_t));
        st->n_logs = 499;
    }
    if (st->n_logs >= st->cap_logs) {
        st->cap_logs = st->cap_logs ? st->cap_logs * 2 : 64;
        st->logs = xrealloc(st->logs, (size_t)st->cap_logs * sizeof(log_entry_t));
    }
    log_entry_t *l = &st->logs[st->n_logs++];
    memset(l, 0, sizeof(*l));
    l->ts = now_sec();
    snprintf(l->action, sizeof(l->action), "%s", action ? action : "");
    snprintf(l->source, sizeof(l->source), "%s", source ? source : "");
    snprintf(l->title_id, sizeof(l->title_id), "%s", title_id ? title_id : "");
    snprintf(l->detail, sizeof(l->detail), "%s", detail ? detail : "");
}

void state_add_logf(state_t *st, const char *action, const char *source, const char *title_id, const char *fmt, ...) {
    char detail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    state_add_log(st, action, source, title_id, detail);
}

void state_set_last_sync(state_t *st, long long ts) { st->last_sync = ts; }
