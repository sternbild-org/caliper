// The Windows guard uses structured exceptions. It has no signal disposition
// to displace before the concurrent calls.
void exercise_concurrent_fault();
void check_concurrent_fault() { exercise_concurrent_fault(); }
