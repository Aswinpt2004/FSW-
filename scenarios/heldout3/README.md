# Held-out set 3

Written after the v3 rules were frozen (git tag `rules-frozen-v3`, commit 1edaec4). No guard rule,
threshold, policy value or safe-controller gain was changed after these files were written. None of
these scenarios was run before the freeze.

H25 and H26 use a harness action added with this set (`pause`: SIGSTOP a process group for some
seconds of wall time, then SIGCONT) to model a host stall. That fault class motivated v3 (the v2
nominal hazard, seed 101), so H25/H26 are not independent of the v3 design. They are reported
separately from H27–H36 in the results.
