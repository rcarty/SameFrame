// strict_test --broken swaps in the wrong half, to prove that each test can fail
#ifdef BROKEN
#define PICK(right, wrong) wrong
#else
#define PICK(right, wrong) right
#endif
