/* Leaks are not the defect class fuzzed here: turn LeakSanitizer off at build time (ASan + UBSan stay on). */
int __lsan_is_turned_off(void) { return 1; }
