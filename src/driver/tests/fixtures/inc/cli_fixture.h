/* Include-path fixture (Issue #2 CLI tests): main.c includes this header via
 * -I, so the test only passes when -I search works. */
int cli_fixture_helper(void);