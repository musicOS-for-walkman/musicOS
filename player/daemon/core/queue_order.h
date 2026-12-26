/* queue_order.h - deterministic shuffle of a play queue.
 *
 * The playback session stores a shuffle *seed* instead of the whole
 * permutation (ADR-0081): a 900-row queue would otherwise be written every
 * time the queue changes, while the seed fits in the small, frequently written
 * state file.  Replaying the pass needs the shuffle to be a pure function of
 * (base order, seed, anchor), so this module uses its own generator instead of
 * libc rand() and always permutes the base order rather than the previous
 * permutation.
 *
 * The algorithm is frozen: changing the generator or the Fisher-Yates loop
 * would make every seed in a saved session.state produce a different queue.
 */
#ifndef PLAYER_CORE_QUEUE_ORDER_H
#define PLAYER_CORE_QUEUE_ORDER_H

#include <stdint.h>

/* Seed for a new shuffle pass: never 0, which means "not shuffled". */
uint32_t queue_order_new_seed(void);

/* Fisher-Yates permutation of `base` into `out` (n entries) with `seed`.
 * `out` may be the same array as `base`.  seed == 0 copies the base order
 * unchanged. */
void queue_order_shuffle(int *out, const int *base, int n, uint32_t seed);

/* Copy `base`, shuffle with `seed`, then move `anchor` to row 0 (swap == 1) or
 * row n-1 (swap == 2); swap == 0 or a missing anchor leaves the permutation
 * alone.  Returns the row of `current` in the result, or -1 when the queue
 * does not contain it.  seed == 0 means "not shuffled": the base order is
 * copied as-is. */
int queue_order_build(int *out, const int *base, int n, uint32_t seed,
                      int swap, int anchor, int current);

#endif /* PLAYER_CORE_QUEUE_ORDER_H */
