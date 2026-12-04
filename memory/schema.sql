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

CREATE INDEX IF NOT EXISTS idx_episodes_session_time ON episodes(session_id, created_at);
CREATE INDEX IF NOT EXISTS idx_facts_key ON facts(fact_key);
CREATE INDEX IF NOT EXISTS idx_tasks_status ON tasks_reminders(status);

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
    ('vad.threshold', '0.50'),
    ('vad.trailing_silence_ms', '500'),
    ('tts.voice_id', 'af_sky'),
    ('tts.speed', '1.0'),
    ('identity.mode', 'auto_from_voice'),
    ('identity.custom_name', ''),
    ('vision.enabled', '1'),
    ('vision.device_id', 'auto'),
    ('vision.trigger_mode', 'on_demand'),
    ('llm.think_mode', '0'),
    ('llm.context_size', '8192'),
    ('llm.gpu_layers', '99'),
    ('gpu.min_vram_mb', '8192'),
    ('weather.default_location', 'Your City'),
    ('git.auto_commit', '1');
