CREATE TABLE IF NOT EXISTS hedging_configurations (
    stage TEXT NOT NULL,
    owner TEXT NOT NULL,
    payload JSONB NOT NULL,
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (stage, owner)
);
