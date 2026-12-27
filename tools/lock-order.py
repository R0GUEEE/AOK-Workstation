#!/usr/bin/env python3
"""Which of AOK's locks are taken in both orders.

    ISH_LOCKORDER=/tmp/order.1 build/ish -f ROOT /bin/sh -c '...'
    tools/lock-order.py /tmp/order.*

Each line of a file is a pair: a lock held, and one taken while it was
(util/lockstats.c). The pairs of every file together make a graph, and a circle
in it is a deadlock that two or more threads can have between them, whether or
not they ever did. Prints the shortest circle through each pair that is in one,
with where each step was seen.

A lock's class is its name, so two locks of one name count as one: a circle can
be of locks that never meet (two terminals, say). Read the stacks before
believing it. A pair of one class with itself is listed apart, and only as `same`
when it was the very same lock, which is a thread waiting for itself.
"""
import collections
import sys


def main():
    seen = collections.defaultdict(dict)
    for path in sys.argv[1:]:
        with open(path, errors="replace") as f:
            for line in f:
                part = line.rstrip("\n").split("\t")
                if len(part) != 6:
                    continue
                held, taken, held_at, taken_at, same, stack = part
                seen[(held, taken)].setdefault((held_at, taken_at), (same, stack))
    after = collections.defaultdict(set)
    for held, taken in seen:
        if held != taken:
            after[held].add(taken)

    def way(start, end):
        came = {start: None}
        queue = collections.deque([start])
        while queue:
            at = queue.popleft()
            if at == end:
                path = [at]
                while came[at] is not None:
                    at = came[at]
                    path.append(at)
                return path[::-1]
            for to in sorted(after[at]):
                if to not in came:
                    came[to] = at
                    queue.append(to)
        return None

    circles = {}
    for held, taken in sorted(seen):
        if held == taken:
            continue
        back = way(taken, held)
        if back is not None:
            ring = [held] + back[:-1]
            first = ring.index(min(ring))
            circles[tuple(ring[first:] + ring[:first])] = True
    for ring in sorted(circles, key=len):
        print("CIRCLE", " -> ".join(ring + (ring[0],)))
        for i, held in enumerate(ring):
            taken = ring[(i + 1) % len(ring)]
            pairs = seen[(held, taken)]
            print("  %s -> %s: %d place(s)" % (held, taken, len(pairs)))
            for (held_at, taken_at), (same, stack) in sorted(pairs.items())[:6]:
                print("    held by %s, taken by %s\n      %s" % (held_at, taken_at, stack[:700]))
    for (held, taken), pairs in sorted(seen.items()):
        if held != taken:
            continue
        for (held_at, taken_at), (same, stack) in sorted(pairs.items()):
            print("SELF %s %s: held by %s, taken by %s\n      %s" %
                  (held, "SAME LOCK" if same == "same" else "", held_at, taken_at, stack[:400]))
    print("%d pairs, %d circles" % (len(seen), len(circles)))


main()
