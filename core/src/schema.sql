-- Схема grogar-core. Спека §18 ДОСЛОВНО (все таблицы/поля/enum).
-- Версия 1. Типы: id/время — INTEGER (Unix epoch, мс), маски прав — INTEGER (uint64).
-- Изменения — только additive, через миграции (meta.schema_version).

CREATE TABLE meta (
    id              INTEGER PRIMARY KEY CHECK (id = 1),
    schema_version  INTEGER NOT NULL,
    server_id       TEXT    NOT NULL,
    server_name     TEXT    NOT NULL DEFAULT 'Grogar',
    tls_fingerprint TEXT    NOT NULL DEFAULT ''
);

CREATE TABLE accounts (
    id             INTEGER PRIMARY KEY,
    login          TEXT    NOT NULL UNIQUE,
    pw_hash        TEXT    NOT NULL,
    nickname       TEXT    NOT NULL,
    color          INTEGER NOT NULL DEFAULT 0,
    avatar_file_id INTEGER REFERENCES files(id),
    state          TEXT    NOT NULL DEFAULT 'active' CHECK (state IN ('pending','active','banned')),
    banned_at      INTEGER,
    ban_reason     TEXT,
    is_owner       INTEGER NOT NULL DEFAULT 0 CHECK (is_owner IN (0,1)),
    created_at     INTEGER NOT NULL
);

CREATE TABLE sessions (
    id          INTEGER PRIMARY KEY,
    account_id  INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    token_hash  TEXT    NOT NULL UNIQUE,
    device_name TEXT    NOT NULL DEFAULT '',
    created_at  INTEGER NOT NULL,
    last_seen   INTEGER NOT NULL,
    revoked_at  INTEGER
);
CREATE INDEX sessions_account ON sessions(account_id);

CREATE TABLE owner_tokens (
    token_hash  TEXT    PRIMARY KEY,
    created_at  INTEGER NOT NULL,
    consumed_at INTEGER,
    consumed_by INTEGER REFERENCES accounts(id)
);

CREATE TABLE invites (
    id         INTEGER PRIMARY KEY,
    code_hash  TEXT    NOT NULL UNIQUE,
    created_by INTEGER NOT NULL REFERENCES accounts(id),
    label      TEXT    NOT NULL DEFAULT '',
    expires_at INTEGER,
    max_uses   INTEGER,
    uses       INTEGER NOT NULL DEFAULT 0,
    revoked_at INTEGER
);
CREATE INDEX invites_creator ON invites(created_by);

CREATE TABLE invite_roles (
    invite_id INTEGER NOT NULL REFERENCES invites(id) ON DELETE CASCADE,
    role_id   INTEGER NOT NULL REFERENCES roles(id)   ON DELETE CASCADE,
    PRIMARY KEY (invite_id, role_id)
);

CREATE TABLE invite_uses (
    invite_id  INTEGER NOT NULL REFERENCES invites(id)  ON DELETE CASCADE,
    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    at         INTEGER NOT NULL,
    ip         TEXT    NOT NULL DEFAULT '',
    PRIMARY KEY (invite_id, account_id)
);
CREATE INDEX invite_uses_account ON invite_uses(account_id);

CREATE TABLE roles (
    id              INTEGER PRIMARY KEY,
    parent_id       INTEGER REFERENCES roles(id),
    position        INTEGER NOT NULL DEFAULT 0,
    name            TEXT    NOT NULL,
    global_perms    INTEGER NOT NULL DEFAULT 0,
    flags           INTEGER NOT NULL DEFAULT 0, -- биты: 1 system, 2 sticky, 4 selfassignable, 8 mentionable
    exclusive_group TEXT
);

CREATE TABLE account_roles (
    account_id  INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    role_id     INTEGER NOT NULL REFERENCES roles(id)    ON DELETE CASCADE,
    assigned_by INTEGER REFERENCES accounts(id),
    at          INTEGER NOT NULL,
    PRIMARY KEY (account_id, role_id)
);
CREATE INDEX account_roles_role ON account_roles(role_id);

CREATE TABLE nodes (
    id               INTEGER PRIMARY KEY,
    parent_id        INTEGER REFERENCES nodes(id),
    type             TEXT    NOT NULL CHECK (type IN ('category','text','voice','dm')),
    name             TEXT    NOT NULL,
    position         INTEGER NOT NULL DEFAULT 0,
    voice_user_limit INTEGER,
    -- канал (text/voice) не может лежать в корне (спека §9)
    CHECK (type IN ('category','dm') OR parent_id IS NOT NULL)
);
CREATE INDEX nodes_parent ON nodes(parent_id);

CREATE TABLE node_acl (
    node_id    INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
    role_id    INTEGER NOT NULL REFERENCES roles(id) ON DELETE CASCADE,
    allow_bits INTEGER NOT NULL DEFAULT 0,
    deny_bits  INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (node_id, role_id)
);

CREATE TABLE messages (
    id           INTEGER PRIMARY KEY,
    node_id      INTEGER NOT NULL REFERENCES nodes(id)    ON DELETE CASCADE,
    author_id    INTEGER NOT NULL REFERENCES accounts(id),
    seq          INTEGER NOT NULL,
    created_at   INTEGER NOT NULL,
    edited_at    INTEGER,
    deleted_at   INTEGER,
    body_md      TEXT    NOT NULL DEFAULT '',
    client_nonce TEXT    NOT NULL,
    UNIQUE (author_id, client_nonce)
);
CREATE INDEX messages_node_seq ON messages(node_id, seq);

CREATE TABLE message_parents (
    child_id  INTEGER NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
    parent_id INTEGER NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
    PRIMARY KEY (child_id, parent_id)
);
CREATE INDEX message_parents_parent ON message_parents(parent_id);

CREATE TABLE attachments (
    id            INTEGER PRIMARY KEY,
    message_id    INTEGER NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
    file_id       INTEGER NOT NULL REFERENCES files(id),
    kind          TEXT    NOT NULL DEFAULT 'file',
    w             INTEGER,
    h             INTEGER,
    duration      INTEGER,
    thumb_file_id INTEGER REFERENCES files(id),
    state         TEXT    NOT NULL DEFAULT 'ready'
);
CREATE INDEX attachments_message ON attachments(message_id);

CREATE TABLE files (
    id           INTEGER PRIMARY KEY,
    sha256       TEXT    NOT NULL,
    size         INTEGER NOT NULL,
    mime         TEXT    NOT NULL DEFAULT '',
    codec        TEXT    NOT NULL DEFAULT '',
    has_alpha    INTEGER NOT NULL DEFAULT 0 CHECK (has_alpha IN (0,1)),
    verified     INTEGER NOT NULL DEFAULT 0 CHECK (verified IN (0,1)),
    state        TEXT    NOT NULL DEFAULT 'pending',
    delete_after INTEGER
);

CREATE TABLE buckets (
    id        INTEGER PRIMARY KEY,
    label     TEXT    NOT NULL,
    endpoint  TEXT    NOT NULL DEFAULT '',
    region    TEXT    NOT NULL DEFAULT '',
    creds_enc TEXT    NOT NULL DEFAULT '',
    capacity  INTEGER NOT NULL DEFAULT 0,
    used      INTEGER NOT NULL DEFAULT 0,
    priority  INTEGER NOT NULL DEFAULT 0,
    kind      TEXT    NOT NULL DEFAULT 's3'
);

CREATE TABLE file_locations (
    id         INTEGER PRIMARY KEY,
    file_id    INTEGER NOT NULL REFERENCES files(id)   ON DELETE CASCADE,
    bucket_id  INTEGER NOT NULL REFERENCES buckets(id),
    object_key TEXT    NOT NULL,
    kind       TEXT    NOT NULL CHECK (kind IN ('primary','backup')),
    state      TEXT    NOT NULL DEFAULT 'active',
    UNIQUE (bucket_id, object_key)
);

CREATE TABLE file_refs (
    id       INTEGER PRIMARY KEY,
    file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    ref_kind TEXT    NOT NULL CHECK (ref_kind IN ('attachment','avatar','emoji','thumb')),
    ref_id   INTEGER NOT NULL,
    UNIQUE (file_id, ref_kind, ref_id)
);

CREATE TABLE emoji (
    id          INTEGER PRIMARY KEY,
    name        TEXT    NOT NULL UNIQUE,
    uploader_id INTEGER REFERENCES accounts(id),
    file_id     INTEGER NOT NULL REFERENCES files(id),
    animated    INTEGER NOT NULL DEFAULT 0 CHECK (animated IN (0,1)),
    created_at  INTEGER NOT NULL
);

CREATE TABLE reactions (
    message_id INTEGER NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    emoji_id   INTEGER REFERENCES emoji(id) ON DELETE CASCADE,
    unicode    TEXT,
    -- ровно одно из: emoji_id | unicode
    CHECK ((emoji_id IS NULL) <> (unicode IS NULL))
);
CREATE UNIQUE INDEX reactions_emoji   ON reactions(message_id, account_id, emoji_id) WHERE emoji_id IS NOT NULL;
CREATE UNIQUE INDEX reactions_unicode ON reactions(message_id, account_id, unicode)  WHERE unicode  IS NOT NULL;

CREATE TABLE pins (
    node_id    INTEGER NOT NULL REFERENCES nodes(id)    ON DELETE CASCADE,
    message_id INTEGER NOT NULL REFERENCES messages(id) ON DELETE CASCADE,
    pinned_by  INTEGER REFERENCES accounts(id),
    at         INTEGER NOT NULL,
    PRIMARY KEY (node_id, message_id)
);

CREATE TABLE read_state (
    account_id    INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    node_id       INTEGER NOT NULL REFERENCES nodes(id)    ON DELETE CASCADE,
    last_read_seq INTEGER NOT NULL DEFAULT 0,
    mention_count INTEGER NOT NULL DEFAULT 0,
    muted         INTEGER NOT NULL DEFAULT 0 CHECK (muted IN (0,1)),
    PRIMARY KEY (account_id, node_id)
);

CREATE TABLE audit_log (
    id           INTEGER PRIMARY KEY,
    at           INTEGER NOT NULL,
    actor_id     INTEGER REFERENCES accounts(id),
    action       TEXT    NOT NULL,
    target_kind  TEXT    NOT NULL DEFAULT '',
    target_id    INTEGER,
    payload_json TEXT    NOT NULL DEFAULT '{}'
);
CREATE INDEX audit_log_at ON audit_log(at);

CREATE TABLE event_log (
    seq          INTEGER PRIMARY KEY AUTOINCREMENT,
    at           INTEGER NOT NULL,
    kind         TEXT    NOT NULL,
    payload_json TEXT    NOT NULL
);