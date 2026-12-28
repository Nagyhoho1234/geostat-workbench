# .gwproj fixtures

Checked-in projects written in older object schema versions, opened by the
migration tests (tests/unit/gw_model/session/test_model_lmc_migration.cpp).
Do not re-save them in place.

| Fixture | Content |
|---|---|
| `lmc_schema1.gwproj` | One `coregionalization_model` at schema 1 (rows of member models, packed upper triangle): Cu/Au, nugget + spherical A = 15, the LMC of the oracle fixture `tests/oracle/v1/cokb3d_lmc_ok`. Read as schema 2 (LMC matrices). |
