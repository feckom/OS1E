PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS settings (
    setting_key TEXT PRIMARY KEY,
    setting_value TEXT NOT NULL,
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS sessions (
    session_id TEXT PRIMARY KEY,
    started_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
    ended_at TEXT,
    summary TEXT
);

CREATE TABLE IF NOT EXISTS episodes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT NOT NULL REFERENCES sessions(session_id) ON DELETE CASCADE,
    role TEXT NOT NULL CHECK(role IN ('user', 'assistant', 'system', 'vision', 'tool')),
    transcript TEXT NOT NULL,
    vision_summary TEXT,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS facts (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    fact_key TEXT NOT NULL UNIQUE,
    fact_value TEXT NOT NULL,
    confidence REAL NOT NULL DEFAULT 1.0,
    source_episode_id INTEGER REFERENCES episodes(id) ON DELETE SET NULL,
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS tasks_reminders (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    content TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'open' CHECK(status IN ('open', 'done', 'cancelled')),
    due_at TEXT,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS tool_logs (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT,
    tool_name TEXT NOT NULL,
    input_json TEXT,
    latency_ms INTEGER,
    status TEXT NOT NULL DEFAULT 'ok',
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

-- What kind of memory a fact is and where it stands; a fact without a row is an active 'fact'.
CREATE TABLE IF NOT EXISTS fact_meta (
    fact_id INTEGER PRIMARY KEY REFERENCES facts(id) ON DELETE CASCADE,
    category TEXT NOT NULL DEFAULT 'fact'
        CHECK(category IN ('fact', 'preference', 'temporary', 'event', 'correction', 'outdated')),
    state TEXT NOT NULL DEFAULT 'active'
        CHECK(state IN ('candidate', 'validated', 'active', 'superseded', 'archived'))
);
-- Replaced values are kept until their fact is deleted.
CREATE TABLE IF NOT EXISTS fact_history (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    fact_key TEXT NOT NULL,
    fact_value TEXT NOT NULL,
    category TEXT NOT NULL DEFAULT 'fact',
    state TEXT NOT NULL DEFAULT 'superseded',
    source_episode_id INTEGER,
    saved_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);
CREATE TRIGGER IF NOT EXISTS facts_history_au AFTER UPDATE OF fact_value ON facts WHEN old.fact_value <> new.fact_value BEGIN
    INSERT INTO fact_history (fact_key, fact_value, category, source_episode_id, saved_at)
    VALUES (old.fact_key, old.fact_value, COALESCE((SELECT category FROM fact_meta WHERE fact_id = old.id), 'fact'),
            old.source_episode_id, old.updated_at);
END;
CREATE TRIGGER IF NOT EXISTS facts_history_ad AFTER DELETE ON facts BEGIN
    DELETE FROM fact_history WHERE fact_key = old.fact_key;
END;

CREATE INDEX IF NOT EXISTS idx_episodes_session_time ON episodes(session_id, created_at);
CREATE INDEX IF NOT EXISTS idx_facts_key ON facts(fact_key);
CREATE INDEX IF NOT EXISTS idx_facts_updated ON facts(updated_at);
CREATE INDEX IF NOT EXISTS idx_fact_history_key ON fact_history(fact_key);
CREATE INDEX IF NOT EXISTS idx_sessions_started ON sessions(started_at);
CREATE INDEX IF NOT EXISTS idx_tool_logs_session_time ON tool_logs(session_id, created_at);
CREATE INDEX IF NOT EXISTS idx_tasks_status ON tasks_reminders(status);

-- Full-text search over conversations and facts, kept in sync by triggers.
CREATE VIRTUAL TABLE IF NOT EXISTS episodes_fts USING fts5(transcript, content='episodes', content_rowid='id');
CREATE TRIGGER IF NOT EXISTS episodes_ai AFTER INSERT ON episodes BEGIN
    INSERT INTO episodes_fts(rowid, transcript) VALUES (new.id, new.transcript);
END;
CREATE TRIGGER IF NOT EXISTS episodes_ad AFTER DELETE ON episodes BEGIN
    INSERT INTO episodes_fts(episodes_fts, rowid, transcript) VALUES ('delete', old.id, old.transcript);
END;
CREATE TRIGGER IF NOT EXISTS episodes_au AFTER UPDATE OF transcript ON episodes BEGIN
    INSERT INTO episodes_fts(episodes_fts, rowid, transcript) VALUES ('delete', old.id, old.transcript);
    INSERT INTO episodes_fts(rowid, transcript) VALUES (new.id, new.transcript);
END;
CREATE VIRTUAL TABLE IF NOT EXISTS facts_fts USING fts5(fact_key, fact_value, content='facts', content_rowid='id');
CREATE TRIGGER IF NOT EXISTS facts_ai AFTER INSERT ON facts BEGIN
    INSERT INTO facts_fts(rowid, fact_key, fact_value) VALUES (new.id, new.fact_key, new.fact_value);
END;
CREATE TRIGGER IF NOT EXISTS facts_ad AFTER DELETE ON facts BEGIN
    INSERT INTO facts_fts(facts_fts, rowid, fact_key, fact_value) VALUES ('delete', old.id, old.fact_key, old.fact_value);
END;
CREATE TRIGGER IF NOT EXISTS facts_au AFTER UPDATE OF fact_key, fact_value ON facts BEGIN
    INSERT INTO facts_fts(facts_fts, rowid, fact_key, fact_value) VALUES ('delete', old.id, old.fact_key, old.fact_value);
    INSERT INTO facts_fts(rowid, fact_key, fact_value) VALUES (new.id, new.fact_key, new.fact_value);
END;

-- Memory Explorer search. The default tokenizer of the two tables above is unicode61 as well,
-- so accents are ignored everywhere.
CREATE VIRTUAL TABLE IF NOT EXISTS tasks_reminders_fts USING fts5(content, content='tasks_reminders', content_rowid='id',
    tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER IF NOT EXISTS tasks_reminders_fts_ai AFTER INSERT ON tasks_reminders BEGIN
    INSERT INTO tasks_reminders_fts(rowid, content) VALUES (new.id, new.content);
END;
CREATE TRIGGER IF NOT EXISTS tasks_reminders_fts_ad AFTER DELETE ON tasks_reminders BEGIN
    INSERT INTO tasks_reminders_fts(tasks_reminders_fts, rowid, content) VALUES ('delete', old.id, old.content);
END;
CREATE TRIGGER IF NOT EXISTS tasks_reminders_fts_au AFTER UPDATE OF content ON tasks_reminders BEGIN
    INSERT INTO tasks_reminders_fts(tasks_reminders_fts, rowid, content) VALUES ('delete', old.id, old.content);
    INSERT INTO tasks_reminders_fts(rowid, content) VALUES (new.id, new.content);
END;
CREATE VIRTUAL TABLE IF NOT EXISTS vision_fts USING fts5(vision_summary, content='episodes', content_rowid='id',
    tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER IF NOT EXISTS vision_fts_ai AFTER INSERT ON episodes BEGIN
    INSERT INTO vision_fts(rowid, vision_summary) VALUES (new.id, new.vision_summary);
END;
CREATE TRIGGER IF NOT EXISTS vision_fts_ad AFTER DELETE ON episodes BEGIN
    INSERT INTO vision_fts(vision_fts, rowid, vision_summary) VALUES ('delete', old.id, old.vision_summary);
END;
CREATE TRIGGER IF NOT EXISTS vision_fts_au AFTER UPDATE OF vision_summary ON episodes BEGIN
    INSERT INTO vision_fts(vision_fts, rowid, vision_summary) VALUES ('delete', old.id, old.vision_summary);
    INSERT INTO vision_fts(rowid, vision_summary) VALUES (new.id, new.vision_summary);
END;
-- Session recaps keep their own copy: sessions has no stable integer rowid to point at.
CREATE VIRTUAL TABLE IF NOT EXISTS sessions_fts USING fts5(session_id UNINDEXED, summary,
    tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER IF NOT EXISTS sessions_fts_ai AFTER INSERT ON sessions WHEN new.summary <> '' BEGIN
    INSERT INTO sessions_fts(session_id, summary) VALUES (new.session_id, new.summary);
END;
CREATE TRIGGER IF NOT EXISTS sessions_fts_ad AFTER DELETE ON sessions BEGIN
    DELETE FROM sessions_fts WHERE session_id = old.session_id;
END;
CREATE TRIGGER IF NOT EXISTS sessions_fts_au AFTER UPDATE OF summary ON sessions BEGIN
    DELETE FROM sessions_fts WHERE session_id = old.session_id;
    INSERT INTO sessions_fts(session_id, summary) SELECT new.session_id, new.summary WHERE new.summary <> '';
END;

-- Existing databases move from the old 400 ms cooldown default once.
UPDATE settings SET setting_value = '150' WHERE setting_key = 'audio.post_tts_cooldown_ms' AND setting_value = '400'
    AND NOT EXISTS (SELECT 1 FROM settings WHERE setting_key = 'migration.cooldown_150');
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES ('migration.cooldown_150', '1');

-- Existing databases move from the old 900 ms pause default once.
UPDATE settings SET setting_value = '600' WHERE setting_key = 'vad.trailing_silence_ms' AND setting_value = '900'
    AND NOT EXISTS (SELECT 1 FROM settings WHERE setting_key = 'migration.silence_600');
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES ('migration.silence_600', '1');

-- Existing databases move from the old 14-turn history default once.
UPDATE settings SET setting_value = '8' WHERE setting_key = 'llm.history_turns' AND setting_value = '14'
    AND NOT EXISTS (SELECT 1 FROM settings WHERE setting_key = 'migration.history_8');
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES ('migration.history_8', '1');

-- Music no longer follows the assistant volume: keep an existing setup equally loud, once.
UPDATE settings SET setting_value = printf('%.2f', CAST(setting_value AS REAL) *
        COALESCE((SELECT CASE WHEN CAST(setting_value AS REAL) > 0.001 THEN CAST(setting_value AS REAL) END
                  FROM settings WHERE setting_key = 'audio.output_volume'),
                 (SELECT CAST(setting_value AS REAL) FROM settings WHERE setting_key = 'audio.volume_before_mute'), 1.0))
    WHERE setting_key = 'music.volume'
    AND NOT EXISTS (SELECT 1 FROM settings WHERE setting_key = 'migration.music_volume');
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES ('migration.music_volume', '1');

-- Lyrics have their own switch; an existing database starts with what captions were set to.
INSERT OR IGNORE INTO settings (setting_key, setting_value)
    SELECT 'ui.lyrics', setting_value FROM settings WHERE setting_key = 'ui.captions';

-- Default OS1E Settings
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES
    ('window.width', '760'),
    ('window.height', '440'),
    ('window.always_on_top', '1'),
    ('ui.bg_primary', '#B84326'),
    ('ui.bg_secondary', '#C4492B'),
    ('ui.wave_color', '#F3DFD2'),
    ('audio.input_device_id', 'default'),
    ('audio.output_device_id', 'default'),
    ('audio.input_gain', '1.0'),
    ('audio.output_volume', '0.85'),
    ('audio.aec_enabled', '1'),
    ('audio.barge_in', '1'),
    ('audio.post_tts_cooldown_ms', '150'),
    ('ui.captions', '0'),
    ('ui.lyrics', '0'),
    ('lyrics.generate', '1'),
    ('vad.threshold', '0.50'),
    ('vad.trailing_silence_ms', '600'),
    ('tts.voice_id', 'af_sky'),
    ('tts.speed', '1.0'),
    ('tts.expressive', '0'),
    ('identity.mode', 'auto_from_voice'),
    ('identity.custom_name', ''),
    ('vision.enabled', '1'),
    ('vision.device_id', 'auto'),
    ('app.author', ''),
    ('ui.startup_morph', '-1'),
    ('llm.think_mode', '0'),
    ('llm.history_turns', '8'),
    ('llm.idle_summary_minutes', '30'),
    ('memory.retention_days', '0'),
    ('memory.auto_facts', '1'),
    ('llm.context_size', '8192'),
    ('llm.gpu_layers', '99'),
    ('gpu.min_vram_mb', '8192'),
    ('weather.default_location', '');
