-- Manual PostgreSQL migration. Run with psql -v ON_ERROR_STOP=1 while all
-- board writers are stopped, AFTER a backup and reconciliation of old boards.
-- No DELETE or UPDATE is performed. Invalid/duplicate data rolls back the
-- whole transaction. Do not run against SQLite or MySQL.
BEGIN;
LOCK TABLE boards IN ACCESS EXCLUSIVE MODE;
-- Preserve API's legacy JSON storage while enforcing exactly one valid UUID.
ALTER TABLE boards ADD CONSTRAINT boards_single_venue_valid CHECK (
    (CASE WHEN jsonb_typeof(venuelist::jsonb) = 'array'
          THEN jsonb_array_length(venuelist::jsonb) = 1
          ELSE false END
     AND (venuelist::jsonb->0->>'id') ~* '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$') IS TRUE
);
CREATE UNIQUE INDEX boards_one_primary_venue_idx ON boards
    ((lower(venuelist::jsonb->0->>'id')));
COMMIT;
-- Rollback, if explicitly needed: DROP INDEX boards_one_primary_venue_idx;
-- ALTER TABLE boards DROP CONSTRAINT boards_single_venue_valid;
-- Issue #35's future typed-column migration must replace these with a
-- constraint on venueid in the same transaction.
