# Benchmark requirements

Boost.UT [1] writes benchmarks and scaling tests as tests, with four
literals beside `_test`.

1. `_benchmark` measures a function and reports its time and its performance counters.
2. `_omicron` tests that a function's time and instruction count grow at most as fast as an expected complexity.
3. `_omega` tests that it grows at least as fast.
4. `_theta` tests that it grows exactly as fast.

A CMake function predicts the cycles of a benchmarked function on
named CPUs with `llvm-mca` [9].

This document states what Boost.UT's benchmarks do.  It serves as
their requirements as well as their description.

## Benchmarks

### Use

```cpp
#include <boost/ut/ub.hpp>

using boost::ut::operator""_benchmark;

auto x = 2.0;

"square"_benchmark = [&x] { return x * x; };
```

The benchmarks are in `boost/ut/ub.hpp`, μb for micro-benchmark as μt
is micro-test, so that tests without benchmarks compile as fast as
before.  Assigning a function to `"name"_benchmark` registers an
ordinary Boost.UT test of type `benchmark`, as `"name"_test` registers
one of type `test`, whose body measures the function.  Benchmarks and tests therefore share a
program, and Boost.UT's runner, reporter, tags and assertions apply to
benchmarks unchanged.  The using-declaration brings in the literal
alone, not Boost.UT's operators.

The function takes no arguments and returns an object, of any type
that can be destroyed, such as a `std::string`.  It reads its inputs from outside itself, as `x` above, so that
the compiler cannot compute them in advance.

The test logs one line for each benchmark.  Boost.UT shows the logs
of passing tests when the program runs with `--success`, and the
program passes its arguments to `run`.  The line below comes from the
`string creation` benchmark in `example/ub.cpp`, on a computer
without performance counters.

```text
string creation: minimum 0.494 ns, median 0.500 ns, deviation 1.1%, counters unavailable, 11 samples of 2097152 iterations
```

`boost::ut::benchmark` sets the options of one benchmark.  The line
below takes 101 samples.

```cpp
boost::ut::benchmark{.name = "x", .options = {.samples = 101}} = f;
```

### Measurement

Boost.UT measures as nanobench does [2].  It doubles the number of
iterations in a sample until one sample lasts at least 1 ms and at
least 1000 resolutions of `std::chrono::steady_clock`.  The clock
resolution is the smallest step the clock shows in ten tries.  The
doubling also warms up caches and branch predictors, so nanobench and
Boost.UT need no separate warm-up.  Boost.UT then times 11
samples of that many iterations, the number of samples nanobench
uses.  `boost::ut::sampler` does the calibration once and takes one
sample at a time, and `boost::ut::measure` takes the samples in a
row.

A scaling test needs more.  Its function goes through inputs, such as
the keys of its searches, and the calibration's calls reach only a few
of them at a large size: without a pass over every key, samples of
1024 searches of 4194304 keys fell from 1482 ns to 56 ns over the run
on an Apple M1 Max.  Only the test knows its inputs, and every count
the library could choose is wrong for some test.  A fixed time misses
most keys of a large container, and one call for each input would
sort $2^{20}$ permutations where the test goes through $2^{20} / N$ of them.
So a scaling test returns `ub::inputs::steady_state(function, calls)`,
the function to measure and the calls that bring it to a steady state
(Georges, Buytaert and Eeckhout [29]), and the library makes the calls,
their results kept, after building each point and before anything is
timed.  The calls are one pass over the function's inputs, or 0 for a
function without any.  A test that returns anything else does not
compile.  The calibration, the samples until the minimum settles and
the test of each point's trend check that the warm-up was enough.

The report gives three numbers for each benchmark.  The minimum time
per iteration is the estimate least disturbed by noise.  Chen and
Revels recommend it because noise on a computer only ever adds time
[6].  The minimum is the number to compare between builds of the same
code, such as builds for different x86-64 levels on one machine.  The
median gives the typical cost.  The median absolute deviation divided
by the median measures the spread.  It equals nanobench's error
percentage, and Boost.UT marks a benchmark "unstable" when it
reaches 5 %, the point at which nanobench warns.

Google Benchmark [3] grows the iterations until a run lasts 0.5 s and
reports the mean, median, standard deviation and coefficient of
variation over repetitions.  Criterion.rs [4] fits a line to the times
of samples of d, 2d, up to Nd iterations and gives bootstrap
confidence intervals.  Catch2 [5] takes 100 samples and resamples them
100,000 times for confidence intervals of the mean and standard
deviation.  Boost.UT reports none of these confidence intervals.

`boost::ut::result_keeper` keeps every result, so that the compiler
computes it, and writes nothing else while the results are timed.
Before the clock starts, it publishes the address of the storage for
the result in a `std::atomic`.  Each call constructs its result in
that storage, destroying the one before, and a
`std::atomic_signal_fence` follows.  After the clock stops, it
withdraws the address.  A signal handler on the same thread could read
the result through the published address after each fence, so the
compiler stores every result.  The fence is no instruction, and the
atomic is written only outside the timed loop.  The standard does not
oblige a compiler to keep work that nothing reads, and no method in
standard C++ does.  Clang and GCC keep the work this way as they do
with inline assembly.  The tools above use inline assembly or compiler
barriers for this, and Boost.UT uses standard C++ only.
`result_keeper` is the one place that decides how results are kept,
so that another way can replace it.

Clang 21 and 23 compiled every other standard method tried into less
work on an Apple M1 Max, and GCC 16 kept the work with most of them.
A fence alone, a `std::atomic_ref` load and a relaxed `std::atomic`
store of part of the result let clang fold the result to a constant
or remove it.  Storing only the address in a `volatile` pointer stored
the address and not the result, with both compilers.
C++26's `std::observable_checkpoint`, in GCC 16, orders observable
behavior and does not keep work.  Writing every byte of the result to
a `volatile` object, as Boost.UT did first, kept the work but added
those writes to every call.

`example/ub.cpp` measures what Boost.UT's `example/benchmark.cpp`
measures, the creation of a `std::string` holding "hello".  That
example times one call and keeps the string with an inline assembly
barrier.  Its time is a tick of the clock, 0 or 42 ns on the M1 Max.
Measured by Boost.UT's sampler with clang 21 and 23, its body took
0.97 ns optimized and 22.6 to 25 ns unoptimized, and
`example/ub.cpp`'s `return std::string{"hello"};` took 0.48 to
0.49 ns and 23.1 to 23.3 ns.  With GCC 16 they took 1.26 and 0.99 ns
optimized, and 50 and 47 ns unoptimized.  Both build and destroy the string in every call.  The inline
assembly also makes the optimized build load the size it has just
stored, to decide whether to free the string, and that body returns an
`int` that is kept as well.

Times in nanoseconds depend on the clock frequency, which turbo,
temperature and power limits change from run to run.  Boost.UT
reports times as measured and does not convert them to cycles.

### Performance counters

On Linux, the CPU's performance counters give the instructions,
cycles, branches and branch misses of each iteration through the
`perf_event_open` system call.  nanobench reads them by default [2].
Boost.UT runs every sample a second time with the counters on, so
that reading them takes no part in the times, and reports their
minimum per iteration beside the time.  Instruction counts barely vary
between runs, so tests can compare them with the counts theory
predicts.

Boost.UT reports whatever counters the computer provides.  On
other systems, or where the kernel or a container refuses access, it
reports times alone and says that the counters are unavailable.

## Scaling tests

### Use

A scaling test measures a function at sizes it chooses within limits
it is given and checks that its time and its instruction count grow
as an expected complexity says.  It passes or fails like any other test.

```cpp
using boost::ut::operator""_theta;

"find_containing_polyhedron"_theta(
    boost::ut::limits{.max_input_size = {1 << 20}},
    boost::ut::complexity::logarithmic) = [&](std::size_t n) {
  auto geometry = make_geometry_system(n);
  return boost::ut::ub::inputs::steady_state(
      [geometry, point] { return geometry.find_containing_polyhedron(point); },
      0);
};
```

`boost::ut::limits` holds the smallest and the largest input size,
`min_input_size` and `max_input_size`, for each input size of the
computation, the n of O(n), and the longest the test may take,
`max_test_duration`.  The assigned function receives an input size,
prepares an input of that size, and returns the function to measure
with the calls that bring it to a steady state, as Measurement says.
Boost.UT measures the returned function as `_benchmark` does, so the
preparation takes no part in the times.

The classes and terms are in `boost::ut::complexity`, so that names
such as `linear` stay out of `boost::ut`.  For several sizes, up to
four, the function receives one argument for each size,
and the expected complexity is a sum of terms.  Each term gives a
class for each size.  The test below expects O(N + M), linear in N and
in M with no term in their product.

```cpp
using boost::ut::operator""_omicron;

namespace complexity = boost::ut::complexity;

"update_position_estimates"_omicron(
    boost::ut::limits{.max_input_size = {1024, 256}},
    complexity::term{complexity::linear, complexity::constant},
    complexity::term{complexity::constant, complexity::linear}) =
    [&](std::size_t n, std::size_t m) { ... };
```

### Sizes

Boost.UT chooses the sizes, since no one chooses them well by hand.
Each input size starts at its `min_input_size`, 16 when none is
given, and grows to its `max_input_size` by a ratio that grows with
the size: $2^{1 / \max(4,\, 64 / \log_2 N)}$, rounded up,
and at least 1 more.  That is 16 sizes an octave at 16, 8 at 256 and
4 from 65536, 107 sizes from 16 to $2^{22}$.  Small sizes cost little and
show effects of small sizes, and of where a size falls in its octave:
on an Apple M1 Max, libc++'s `std::ranges::lower_bound` took 4.3 ns
at 29 to 32 elements and 11 ns at 38 to 43, and a fixed ratio falls
at the same places in every octave, the square root of 2 at two.
Large sizes cost much, and 4 an octave still place a change point
within a quarter of an octave.  The `max_input_size` is a limit the
test may give, such as the 1 GB that `std::accumulate` would need.
The `min_input_size` moves the start past sizes the test does not
mean, such as the caches for `std::accumulate`.

The ratio follows from the check.  Whether a set of sizes could decide
a bound depends only on the terms, the noise floor of 1 % and the
share of 10 %, so Boost.UT computes it before measuring anything.
Choosing sizes this way cannot bias the check, since it looks at no
times.  A 10 % $N \log N$ term against N needs 15 sizes from 16 to 262144
at a ratio of 2, 24 from 16 to 46341 at the square root of 2, and 68
from 16 to 5312 at the eighth root of 2.  The finer the ratio, the
less a test measures, but the more it relies on the noise of
neighbouring sizes being independent, which the effects of small
sizes and caches are not.  Sizes rounded up are never below the
ratio's ideal, with a relative margin of 10^-12 so that sizes whole
within rounding do not rise by 1.

The sizes go the whole way to their `max_input_size`.  A cost that is
not the expected complexity, such as a change point in the cost of
each element where the data leaves a cache, shows only over the whole
range, and sizes that stop as soon as the check could decide hide it.
The test duration and the memory limit stop the sizes earlier.  The
test duration is the test's `max_test_duration`, 3 min by default, or
the seconds given with `--benchmark-max-test-duration` if fewer.  At
each step Boost.UT builds the largest point, measures the time to
build it, and times calls of it for at least 1 ms, with their results
kept.  It predicts the time of every point of the next step from the
call by the expected terms, at 2 times 11 samples, as much again to
calibrate, and half again for the points measured in two stages, and
adds the time to build each point in proportion to the product of the
sizes.  The sizes stop when the time predicted exceeds the test
duration or the bytes of the largest point's records the memory
limit, before any point that would exceed them is built.  Points that
need more than 11 samples to settle, and costs that grow faster than
the expected complexity, make a test take longer than its
`max_test_duration`.  A test whose sizes, within their limits, could
not decide its bounds fails without measuring.

The memory limit is the bytes given with
`--benchmark-max-memory-bytes`, and without it the test's
`max_input_size` is the limit.  The test system gives both limits,
since it knows the computer and how many tests it runs at once, and
Boost.UT asks nothing of the system it runs on.  As in the
external-memory model of Aggarwal and Vitter [14], an input size is N,
the number of records, and a record is what the computation stores
for each: a byte, a word, a pointer or a block of bytes.  The bytes
of a point are each N times the `record_bytes` of the limits,
summed.  A test without `record_bytes` has no memory limit.  The rest
of the memory of a computation is overhead and is not counted: the
allocator's, the nodes', spare capacity, and the inputs, which are
part of the test's memory but not of the benchmark's.  The overhead
can be large.  A node of `std::map<std::size_t, std::size_t>` took 48
bytes on the M1 Max, for 16 bytes of value.  macOS kept the freed
blocks of a test whose sizes grew, up to 12 GiB, until the program
ended, and tests whose records took 3 GiB took 14 to 20 GB at their
peak.

The test system may also give the levels of the memory hierarchy,
fastest first, with `--benchmark-cache-size-bytes` and
`--benchmark-cache-line-bytes`, one number of bytes for each level in
each list, separated by commas.  In the external-memory model a level
has M, the records its memory holds, and B, the records a block
moves, and a computation's cost is the blocks it moves.  A cache's
block is its line, and a translation lookaside buffer is a level too,
whose block is a page and whose memory is its entries' pages.  The
levels are in bytes, since computers report them in bytes, and
Boost.UT divides them by `record_bytes`, with B at least 1.  A test
with `record_bytes` reports each level's M and B, so that a change
point in its cost can be compared with M.  Lists that cannot be read
or differ in length fail every scaling test before it measures.  A
test system that runs tests on every core at once gives a shared
cache's memory divided among them.

For several sizes, Boost.UT varies each size over its list twice, once
with the others at their smallest and once with the others at their
largest.  The second pass shows terms in the product of the sizes.  It
also measures the diagonal, the k-th size of every list together, or a
list's last size if it has fewer.  With the others fixed together, a
product of sizes is a multiple of the products of fewer of them, and
only points where several sizes grow at once tell them apart.  Without
the diagonal, four nested loops over four sizes failed their lower
bound.  `boost::ut::scaling` sets the options of the measurement.

A scaling test measures its points in stages, in order of the product
of their sizes, and builds each point's data only for its stages.  A
stage holds the points within a factor of 2 of its first whose
records together stay within the memory limit, and takes rounds of
one sample of every point.  A slow period of the computer, such as
other programs
running or the thread moving to a slower core, then slows every point
of the stage a little rather than one point entirely.  The rounds
continue past the first 11 until no point's minimum has dropped by
more than 1 % in the last 5 rounds, and stop at 101.  The next stage
keeps the points in the top half of the factor, which are sampled in
both, and frees the others.  The data of every point at once would
take 3.4 times that of the largest with the square root of 2, and 6.3
times with 4 sizes an octave.

A point whose times still change over the run measured no steady
state, and the test fails.  Mann and Kendall's test finds a trend in
the order the samples were taken, and the slope of Theil and Sen, the
median slope between every two samples, gives the change over the
run.  A trend counts when it is significant at 0.001, divided among
the trends and shifts the test compares, and changed the times by at
least 10 %.  A test of 513 points compared at 0.001 each would find a
trend by chance in about every other run, and a computer whose speed
drifts by 1 or 2 % over a long run makes trends significant that
matter to no check.  On an Apple M1 Max, samples of 1024 lookups of a map of
4194304 keys fell from 1482 ns to 56 ns over the run, and in a run of
every test no other point changed by more than 6 %.

A point sampled in two stages fails the same way when Mann and
Whitney's test finds its samples in the second differ from those in
the first, significant at the same level and by at least 10 % of the
median, since a stage that ran slower would otherwise look like a
change point in the cost.

A scaling test fits the median of each point's samples, not the
minimum.  The cost of a computation whose work depends on its data,
such as a sort, varies with the input, and the theory of its average
case is the expected cost over the inputs.  The minimum over samples
picks the cheapest inputs measured and leans toward the best case.
The median is close to the mean when the times cluster, and it still
ignores the interruptions of the computer, which only ever add time.
A scaling test therefore measures the average case over the inputs
the function it is given supplies.  The inputs are the test's
responsibility, and a test of an average case makes them random and
makes them before anything is timed.  A worst case needs inputs built
to be worst, which random inputs are not.

### Complexity classes

Boost.UT names six classes, in increasing order.

1. `constant`, 1.
2. `logarithmic`, $\log N$.
3. `linear`, N.
4. `linearithmic`, $N \log N$.
5. `quadratic`, $N^2$.
6. `polynomial`, $N^k$ with k above 2, reported with the fitted k.

`boost::ut::complexity::power{k}` expects growth as N to the degree
k, any positive number, such as `power{4}` for $N^4$, `power{1.5}` for
$N^{1.5}$ and `power{0.5}` for the square root.  A power lies among the
classes by its degree.

The report of a one-size test gives the slope of $\log T$ against $\log N$
over the larger half of the sizes, at least 3, as information.  It
decides nothing.

### Bounds

The three literals take their names from Knuth's notations [7].
Knuth read O(f(N)) as order at most f(N), Omega(f(N)) as order at
least f(N), and Theta(f(N)) as order exactly f(N).  He spelled the
first "big Omicron".

1. `_omicron` passes when the upper bound holds, that growth is at most the expected complexity.
2. `_omega` passes when the lower bound holds, that growth is at least the expected complexity.
3. `_theta` passes when both hold.

Each registers a test whose type is its bound, `omicron`, `omega` or
`theta`, so that the report names the bound beside the test.

`_omicron` states the usual requirement, that a computation scales no
worse than its design.  `_theta` also fails when the time grows more
slowly than expected, which happens when the compiler removes the work
or the test measures the wrong thing.  `_omega` states a lower bound,
for example that a cache really does cost time in proportion to its
size.

### Theory

Knuth defined the notations for functions of one variable [7].
Algorithms often have several sizes, such as a geometry system with N
tags and M polyhedrons.  Several variables are harder than they look,
because the sizes can grow together in many ways.  Howell showed that
the usual two-variable definition lacks properties that algorithm
analysis relies on [8], and Rutanen and others give a definition that
works for several variables [10].  A bound such as O(N + M) holds
however N and M grow.  A class for each size alone cannot state it,
because N + M and N M are both linear in each size with the other
fixed.  Boost.UT therefore takes the expected complexity as a sum
of terms.

Goldsmith, Aiken and Wilkerson measure scaling empirically by fitting
$y = a + b x$ and $y = a x^b$ to measurements over workloads of different
sizes [11].  Boost.UT fits in the same spirit.

### Deciding a bound

One check decides every scaling test, with one size or several.  It
fits the medians as a sum of terms by least squares weighted by the
inverse squares of the medians, so that it minimizes relative
residuals.  The fitted terms are the expected terms, the terms they
dominate and a constant.  An expected term dominates itself with some
of its classes replaced by `constant`, such as N M over N, since every
factor is at least 1, and with the class of one size one step lower,
its leading lower-order term, such as N under $N \log N$.  Theta allows
these terms, and nested loops have them, as the cost of entering each
inner loop.  In order, the classes are $1$, $\log N$, $N$, $N \log N$, $N^2$, $N^3$
and on, and a `power` lies among them by its degree.  In a term,
`polynomial` means $N^3$, or N to the degree of a `power`.

A challenger is an expected term with the class of one size one step
higher, or the product of all sizes.  A term counts when three things
hold.

1. Its coefficient is positive.
2. Noise alone would rarely make it improve the fit as much as it does.
3. It contributes at least 10 % of the fitted time where every size is at its largest.

The upper bound holds when no challenger, added to the fit, counts.
The lower bound holds when every expected term counts against the fit
without it.  A term that is constant in every size counts as present.

The second condition is a one-sided F test with 1 degree of freedom
for the term [13].  The noise is the variance of the medians relative
to them, estimated from the samples of each point.  The standard
deviation of the samples is 1.4826 times their median absolute
deviation, and the variance of their median pi/2 times that variance
over their number, as for normally distributed samples.  The relative
variances are pooled over the points with the number of samples less
one of each as degrees of freedom, so that 5 points of 12 samples
give 55.  The noise is at least 1 % relative, because samples taken
in one process are not independent and understate the noise.  When
the floor decides, the noise counts as known and the test uses the
chi-squared distribution of 1 degree of freedom.  One run of the tests
makes about a hundred comparisons, so each test may find noise
significant with probability 0.001, divided among the terms it
compares.

The third condition separates a real change of class from a small
systematic misfit.  With many samples the F test finds a misfit of a
few percent significant, such as the cost per level of a search
rising with the size as the cache fills.  A term that contributes
less than 10 % of the time at the largest sizes does not change the
class at the sizes measured.  The report gives the challenger that
fits best, with its share and its probability.

N and $N \log N$ are hard to tell apart.  The log-log slope of $N \log N$ is
$1 + 1 / \ln N$, about 1.14 to 1.07 for $N$ from $10^3$ to $10^6$.  Separating
them needs sizes spanning several decades, so a test that expects one
of them spans as many decades as its run time allows.

### Times and instruction counts

A scaling test checks its bound twice, once on the times and once on
the instructions per call, and passes only when both pass.  The times show what a computer actually spends, including
caches and memory.  The instruction counts barely vary between runs,
so they show the growth of the work itself without noise.  A test
whose times pass and whose counts fail, or the reverse, points at the
memory system or at noise, and the report gives both checks.  Where
the computer provides no counters, the test decides on the times
alone and reports that the counters are unavailable.

### Memory levels in the expected complexity

This section is a design whose decisions are made and which is being
built.  It follows the external-memory model of Aggarwal and Vitter
[14] and its cache-oblivious form [15], in which a computation of N
records costs its operations and the blocks it moves between levels
of memory.  Each level has M, the records its memory holds, and B,
the records a block moves.  A level changes the cost of each unit of
work past its M, and in none of the tests here does it change the
complexity class: a binary search is still logarithmic and a sort
still $N \log N$.  A bound therefore holds over the whole range once
the model includes the levels.

#### The cost model

The time of a call is a sum of three kinds of terms, each linear in
its coefficient.

1. The expected terms and the terms they dominate, as the check fits them now.
2. Periodic fluctuations, which the theory of the algorithm gives.
3. One memory term for each level, zero below the level's breakpoint ψ.

The instruction counts have no memory terms, since a level changes
the time of an instruction and not their number.  Where a computer
gives counters, a change in the times alone is a level, and a change
in both is the algorithm.

#### Periodic fluctuations

The analysis of algorithms gives costs of the form f(N) (c + P(log
N)), with P periodic of period 1, as for mergesort, whose average
cost is N lg N plus N times a periodic function of lg N, which
Flajolet and Golin found with the Mellin transform [20].  Two forms
are fitted.

1. `table_expansion`: a dynamic table that grows by a factor g when full, as in Cormen, Leiserson, Rivest and Stein [21], copies every record at each expansion.  The records copied in reaching N, the sum of the capacities below N, is an exact column, and g is chosen among 1.5 and 2 by the smaller residual.  This is the cost that segments of `push_back` split at every expansion.
2. `fourier_fluctuation`: where the theory gives a period but no shape, as for the floor of $\log_2 N$ of a binary search, the leading term times $\sin(2 \pi k \log_2 N)$ and $\cos(2 \pi k \log_2 N)$ for k up to the harmonics given, at most 1 at 4 sizes an octave.

#### Memory terms

A memory term's form follows the test's access pattern, not its
complexity class.  With least recently used replacement, which the
caches of the computers here approximate, these are the misses of
one access past the breakpoint $\psi$, in records, with $f(N)$ the
leading term.

| Access pattern | Misses past $\psi$ | Example |
|---|---|---|
| `uniform` | $f(N) \left(1 - \psi / N\right)$ | hashed lookups, each record as likely |
| `cyclic` | $f(N)$, a step at $\psi$ | repeated scans, such as `std::accumulate` |
| `halving` | $f(N) \log_2(N / \psi) / \log_2 N$ | binary search, tree search, quicksort |

1. Uniform: under the independent reference model with equal probabilities, the cache holds a uniformly random set of its records, so an access hits with probability $\psi / N$.  This follows from the model and is the case in which the approximation of Che, Tung and Wang is exact [22].
2. Cyclic: least recently used replacement evicts the record a loop larger than the cache needs next, so every access misses [23].
3. Halving: a search that halves its range visits one record of each depth, and the top $\log_2 \psi$ depths, which every search visits, stay in the cache.  The misses are the depths below them, $\log_2(N / \psi)$.  This follows from the model.

B does not appear, since one block holds B records of a scan and one
record of a random access, and its factor is in the coefficient.

#### Breakpoints

The breakpoint $\psi$ of a level is a parameter of the fit, as in
Muggeo's segmented regression [16], and the memory term is a hinge in
the sense of Friedman's adaptive regression splines [24].  $\psi$ is
the $N$ at which the level fills, not $M$, since a structure keeps
more than its records.  The fit searches $\psi$ by the squares of the
fit at each candidate, the profile, within bounds from the model.

1. For records of $r$ bytes, $\dfrac{M}{B\left(\lceil r / B \rceil + 1\right)} \le \psi \le \dfrac{M}{r}$.  $\psi$ is at most $M / r$, since a structure keeps at least its records, and at least the lower bound, since the level holds $M / B$ blocks and a record lies in at most $\lceil r / B \rceil + 1$ of them, however the structure lays them out.  A breakpoint at N 63 for records of 8 bytes, 2066 bytes per record in a 128 KiB cache of 128-byte lines, lies below its 512.
2. The breakpoints of the levels are in order of their M.
3. A memory term's coefficient is at least 0, since misses cost time.
4. At least a share of the points, the model's trimming, lie below each breakpoint, above it and between it and the next, the trimming of Bai and Perron [28], whose critical values cover shares of 0.05 to 0.25 [39, 40].  The scaling tests keep 0.15.  Near the edge of the sizes a memory term covers almost every point, and for halving access it is then a sum of the expected terms: at N 29, sort's term took the place of $N \log N$ and failed its lower bound, and breakpoints at N 27 to 63 gave 2000 to 4700 bytes per record.

A breakpoint at a bound, or with a negative coefficient, is not
identified and is reported so, without a value.  An identified
breakpoint has an interval, the $\psi$ whose squares stay within
those the F distribution allows at the significance level, as for any
nonlinear least squares [25], and gives the bytes the structure keeps
for each record, $M / \psi$.

A breakpoint exists only if its memory term does, so a search over
candidate breakpoints finds an improvement by chance at one of them,
the problem Davies described [27].  A memory term therefore counts
only when it improves the fit significantly at the significance level
divided among the candidates searched, as the check divides it among
its comparisons.  With the cache options, a test fits one memory term
for each level.  Without them, it adds levels one at a time, up to 3,
while each is significant, as in the sequential tests of Bai and
Perron [28].  The Schwarz criterion, which Yao used for the number of
change points [26], chose a level in 13 of 200 runs of linear times
with noise alone, and the test above in 2 of 2000, the significance
level.  The number is capped, since free hinges in a convex sum could
take up a challenger and keep the upper bound from failing.
`decidable` includes the memory and periodic terms, so that it does
not overstate the power of a check.

#### Synthetic tests

The fit is tested before it decides any test, on times made from the
model with known parameters at the sizes of the ladder: a level with
known ψ and coefficient, a table expansion with known g, a
fluctuation with known amplitude, and noise of known size.  The fit
must recover each parameter within its interval, fail the upper bound
of linear times with a hidden $N \log N$, and find a level in pure noise
no more often than the significance level.  The expected values come
from the parameters, never from the fit.

#### Interface

```cpp
namespace boost::ut::complexity {
enum class access_pattern { uniform, cyclic, halving };
struct table_expansion { std::vector<double> factors{1.5, 2.0}; };
struct fourier_fluctuation { double base = 2.0; std::size_t harmonics = 1; };
struct cost_model {
  std::vector<term> expected{};
  std::optional<table_expansion> expansion{};
  std::optional<fourier_fluctuation> fluctuation{};
  std::optional<access_pattern> access{};
  double trimming = 0.15;  // the least share of the points beside a breakpoint
};
struct breakpoint_bounds { double lower{}, upper{}; };  // in records
struct breakpoint {
  std::optional<double> psi{};  // empty when not identified
  double lower{}, upper{};      // its interval
};
struct cost_fit {
  fit linear{};                         // the coefficients at the breakpoints
  std::vector<breakpoint> breakpoints{};  // one for each level fitted
  std::optional<double> growth_factor{};  // the g of the table expansion
};
auto fit_cost(const cost_model&, std::span<const double> sizes,
              std::span<const double> values,
              std::span<const breakpoint_bounds>, const noise& = {}) -> cost_fit;
}  // namespace boost::ut::complexity

"map find"_theta(limits{...},
                 complexity::cost_model{.expected = {complexity::logarithmic},
                                        .access = complexity::access_pattern::halving}) = ...;
```

#### Measuring the levels

The test system passes the levels in, and `tools/ub_memory_levels`
measures them.  The tool implements the theory below and nothing
else.  Every rule in it follows from an equation here, and the tests
of the theory below check each equation before the tool measures a
computer.  `tools/ub_record_bytes` measures the bytes the containers
of the tests keep for each record, as they ask `operator new` for
them.

##### The line and the page

Saavedra and Smith [17] and McVoy and Staelin [31] find the block of a
level from loads a stride $s$ apart, over more memory than the level
holds.  McVoy and Staelin take the line as the smallest stride whose
loads take as long as those of main memory [31, section 6.2].  The
tool loads pairs of addresses $x$ and $x + s$, with $x$ uniform over
the words of the memory, and the second load misses a level of block
$B$ when it lies in another block than the first.  That happens with
probability

```math
m(s) = \min\left(1, \frac{s}{B}\right).
```

The memory is larger than the caches hold and spans more pages than
the TLBs hold, so the first load of a pair misses every level, and
the second misses the caches with block $L$, the line, and the TLBs
with block $P$, the page.  By the sum of the costs of the levels a
load misses, below, the time of a pair is

```math
t(s) = t_0 + c \min\left(1, \frac{s}{L}\right) + d \min\left(1, \frac{s}{P}\right),
```

over strides that double from a word to the largest page the tool
allows.  The tool fits $t(s)$ by least squares at each pair of powers
of 2 $L < P$ among the strides and takes the pair of the least
squares, each with its interval from the F distribution [25].

1. The line lies within the bounds of the standard library, `std::hardware_constructive_interference_size` to `std::hardware_destructive_interference_size`.  These are constants of the target and its ABI, not of the computer: on an Apple M1 Max, whose line is 128 bytes, Apple clang gives 64 to 256 and LLVM 23 gives 64 to 128.
2. The page is a multiple of the line.

##### The capacity of a level

Under the independent reference model of Aho, Denning and Ullman
[32], each load refers to one of $n$ blocks with a fixed probability,
independent of the loads before it, and King analyzed demand paging
under it [33].  The tool loads blocks uniformly, each with probability
$1 / n$.  Whichever $C$ distinct blocks a level holds, the next load
hits it with probability $C / n$, since the load does not depend on
what the level holds.  A fully associative level of $M$ bytes and
block $B$ that is full holds $C = \min(n, M / B)$ of the blocks,
whatever its replacement, so the share of loads that miss it is

```math
m(W) = 1 - \min\left(1, \frac{M}{W}\right)
```

over $W = n B$ bytes.  This is the uniform memory term of the cost
model, with $\psi = M / B$ blocks.

A set-associative level of $S$ sets of $a$ ways places each block in
the set its address gives, and the same argument holds in each set
while each set receives $n / S$ of the blocks.  This holds when the
set index lies within the page offset, $S B \le P$ for a page of $P$
bytes, since the tool's memory is contiguous in virtual memory.  When
the index uses bits above the page offset of a physically indexed
cache, the frame the operating system gives each page decides which
of $K = S B / P$ groups of sets its blocks enter, the page's color
[34].  Kessler and Hill report that arbitrary placement of pages
causes conflicts in such caches that careful placement avoids [34].
The colors are taken as uniform and independent among the pages.  A
program cannot see the frames of its pages, so only the measurement
of a computer checks this assumption.

A page holds $G = P / B$ blocks, one in each set of its color's group
of $G$ sets.  Let a series load $N$ blocks spread evenly over the $G$
positions within a page.  The blocks at one position lie in pages of
random colors, so the blocks a set receives number $X$, binomial with
$N / G$ trials and probability $1 / K$.  A load enters a set with $X$
blocks with probability $X / N$, and hits with probability
$\min(1, a / X)$, so, over the $S = G K$ sets,

```math
h(N) = \frac{1}{N} \sum_{\text{sets}} \min(X_{\text{set}}, a),
\qquad
\operatorname{E} h(N) = \frac{G K}{N} \operatorname{E} \min(X, a),
\qquad
X \sim \operatorname{Binomial}\left(\frac{N}{G}, \frac{1}{K}\right),
```

the occupancy of balls in bins [35, chapter 5].  The line series
below loads $N = W / B$ blocks, with $W / P$ trials, and the page
series $N = W / P$, with $W / (P G)$ trials.  With $K = 1$ this is
$\min(1, C / N)$ for $C = a G$ blocks, the hinge.  With $K > 1$ the
hit rate falls below 1 before $N$ reaches $C = a S$ and stays above
$C / N$ past it, a curve rather than a hinge, as steep as $a$ is
large.  $S$, $B$ and $P$ are powers of 2, so $K$ is a power of 2, and
the fit has $K$ as a parameter of the level, besides $C$.

##### Caches and TLBs together

The tool measures two series over a ladder of $W$ fixed before it
measures.  The line series loads every line of $W$ bytes, $W / L$ of
them for a line of $L$ bytes, and the page series loads one line of
each page, $W / P$ of them, line $i \bmod P / L$ of page $i$, so that
its lines spread evenly over the positions within a page.  Counted in
pages, $x = W / P$:

| Level | Line series fills at | Page series fills at |
|---|---|---|
| cache of $C$ lines | $x = C L / P$ | $x = C$ |
| TLB of $E$ entries | $x = E$ | $x = E$ |

So a TLB appears at the same $x$ in both series, and a cache $P / L$
times further in the page series.  The tool fits both series
together, with one $t_0$ and one cost for each level in both, as the
sum of costs below gives.  It fits each level of one capacity as
either kind with $K = 1$, and takes the kind of the smaller sum of
squares.  The two hypotheses then have the same parameters, so the
squares compare directly.  A cache's $K > 1$ is then a nested
addition, which counts only when it improves the fit significantly
at the significance level divided among the candidates of capacity
and $K$ searched.

The time of a load is the sum of the costs of the levels it misses:

```math
t = t_0 + \sum_i c_i m_i + \sum_j d_j m_j,
```

the average memory access time of Hennessy and Patterson [36], with
the global miss share $m_i$ of each cache level $i$ and $m_j$ of each
TLB $j$.  This assumes that a load which misses a level misses the
smaller levels too, as the uniform loads do, since the smaller levels
hold fewer of the blocks.

One $t_0$ for both series requires that a load take the same work
outside the memory in both.  The loads of a series depend on each
other, so the work of drawing the index and computing the address of
each lies in its time.  The tool computes the address of block $i$ in
both series with the same instructions,

```math
a(i) = i\,S + (i \mathbin{\&} k)\,L,
```

with $S = L$ and $k = 0$ in the line series and $S = P$ and
$k = G - 1$ in the page series.  The mask gives $i \bmod G$ only when
$G$ is a power of 2, so the tool requires that, and a division would
take another time in the page series.  At one page both series hit
every level, so the sum of costs gives both the time $t_0$.  The tool
tests that by the F test of the two means against one, with the pure
error of the repeats, and stops with a failure when the probability
lies below the significance level.

A TLB miss reads the page's descriptor from the page table, 8 bytes
for each page on AArch64 [37], held in the caches like other data
[38].  Both series touch $x$ pages, whose descriptors take $8 x$
bytes, and every miss of the largest TLB loads one of them uniformly.
So a cache level $i$ adds to both series the term

```math
e_i \, m_E(x) \, m_i\left(\frac{8 x}{L}\right),
```

with $m_E$ the miss share of the largest TLB and $m_i$ the miss share
of the cache over the $8 x / L$ lines of the descriptors, with a
coefficient $e_i$ of its own.  For the 128 KiB L1d and pages of
16 KiB the descriptors fill it at $x = 16384$, $W$ = 256 MiB.  The
term follows from the levels already fitted, so it adds no capacity
to estimate.

##### Steady state

The argument above needs only that a level hold $C$ distinct blocks
of the tool's memory, not any particular $C$.  So one pass over the
$n$ blocks of a series, before the timed loads, fills every level of
a demand-fetching hierarchy with blocks of the memory, and the timed
loads start in the steady state.  The timed loads at each size number
$T$, and the share that miss has a binomial standard deviation of at
most $1 / (2 \sqrt{T})$.  The sizes run in random order, as in
experimental design [18], with $r$ repeats of each, and the spread of
the repeats is the pure error of the F intervals [13].

The time of a load must depend on $N$ only through the levels it
misses, so the index of each load is drawn in a time that does not
depend on $N$.  Drawing by rejection takes a number of draws that
depends on $N$, and the time of a load then varies with $N$ by more
than the levels do.  The tool takes the high word of the product of a
64-bit random word $u$ and $n$, as Lemire does without his rejection
step [42]:

```math
i = \left\lfloor \frac{u\,n}{2^{64}} \right\rfloor.
```

Each index is the image of $\lfloor 2^{64} / n \rfloor$ or
$\lceil 2^{64} / n \rceil$ words, so its probability differs from
$1 / n$ by less than $2^{-64}$, far below the binomial deviation of
the loads.  The pairs of the line and the page draw $x$ the same way.

##### A minimally loaded computer

An operating system keeps running while the tool measures, and other
programs may run too.  Their effect on the tool takes three forms,
each with its own theory.

###### Stolen time

Interrupts, other threads and the refills of the caches after them
only delay the loads of the tool, and never speed them up.  Chen and
Revels model a measured time as the time without them plus
non-negative delays [43, section III-A]:

```math
t = t^\ast + \sum_k \tau_k, \qquad \tau_k \ge 0,
```

so every time is at least $t^\ast$, and the delays make the
distribution of the times skewed and often multimodal.  They estimate
$t^\ast$ by the least time, a robust estimator of location that does
not follow the modes, as the median does [43, section IV-B].  The
least time underestimates $t^\ast$ only by the error of the timer, so
each timing lasts many ticks of the clock.

So the tool times each repeat in $k$ chunks of $T / k$ loads, and
takes one of two estimators of the time of the repeat from them.  A
chunk is long against the resolution of the clock and short against
the time between interruptions.  The repeats of either estimator keep
the pure error of the F intervals.  Kalibera and Jones separate the
variation of each level of repetition in this way [44], and Hoefler
and Belli require such statistics to be stated with their assumptions
[45].  Petrini, Kerbyson and Pakin show that the interference of an
operating system can dominate measured times [46].

The least chunk time is the estimator of Chen and Revels.  It also
takes the chunk with the fewest misses.  The miss share $m$ of a level
in a chunk has the binomial standard deviation
$\sqrt{m (1 - m) k / T}$, and the least of $k$ chunks lies about the
expected largest of $k$ standard normal deviates, $\sqrt{2 \ln k}$,
of those below the mean.  Relative to the time $t_0 + c\,m$ of a level
of cost $c$, the bias is at most

```math
\sqrt{2 \ln k}\,\sqrt{\frac{k}{T}}\;\max_m \frac{c \sqrt{m (1 - m)}}{t_0 + c\,m}
\approx \sqrt{2 \ln k}\,\sqrt{\frac{k}{T}}\;\frac{\sqrt{R}}{2},
\qquad R = \frac{c}{t_0},
```

the maximum lying near $m = 1 / R$.  On the M1 Max main memory costs
about 20 times $t_0$, so with $T = 2^{22}$ the bias is 0.36 % at
$k = 4$ and 1.03 % at $k = 16$, against the floor of the relative
noise, 1 %.  So this estimator takes few chunks, each long.

The median chunk time has no such bias, since the miss share of a
chunk is nearly symmetric about its mean.  It stays within the times
of the undelayed chunks while fewer than half of the chunks are
delayed, its breakdown point of $1 / 2$ [49].  It follows two modes
when half of the chunks or more are delayed, which is the objection
of Chen and Revels to it [43, section IV-B].  So this estimator takes
many chunks, each short.

Neither estimator holds under every load.  The tool offers both, and
the comparison with what the computer documents, below, judges the
one taken.

###### Shared capacity

The L2 of the M1 Max serves 4 performance cores, as
`hw.perflevel0.cpusperl2` gives, and the system level cache serves all
of them.  Under the independent reference model the approximation of
Che, Tung and Wang gives every block of a least recently used cache
one characteristic time $T_C$ [22].  A block $b$ loaded at the rate
$\lambda_b$ is in the cache with probability
$1 - e^{-\lambda_b T_C}$, and

```math
\sum_b \left(1 - e^{-\lambda_b T_C}\right) = C.
```

The blocks of other programs enter that sum as more blocks.  The
tool loads its $n$ blocks at one rate, so they hold $C' = C - O$ of
the cache, where $O$ is what the others hold, and each load of the
tool hits with probability $C' / n$.  So the tool measures $C'$.  When
the others load at rates that do not change during the measurement,
$C'$ is a constant and the theory above holds with it.  The tool
cannot tell $C$ from $C'$, so a level that other programs share has a
measured capacity at most its documented one.  An interval wholly
below the documented capacity of a shared level is consistent with
sharing, and an interval wholly above it is a failure of the theory.
Chandra, Guo, Kim and Solihin predict the share of each thread in a
shared cache in this way [47].

###### The core

The M1 Max has 8 performance cores, in two clusters of 4 that each
share an L2 of 12582912 bytes, and 2 efficiency cores that share an L2
of 4194304 bytes.  The L1d is 131072 bytes on a performance core and
65536 bytes on an efficiency core.  The line, 128 bytes, and the page,
16384 bytes, are the same on both.  macOS cannot bind a thread to a
core.  It places a thread by its quality of service class, and Apple
describes the user-interactive class as the one that emphasizes
performance [48].  In theory a measurement can run in these ways.

1. On one core of a known kind.  The measurement sees one hierarchy, and every level is compared with that kind.  This needs a thread bound to a kind of core, which macOS does not offer.
2. On one core of an unknown kind.  The measurement sees one hierarchy, which is one of the two kinds.  The kinds differ in their L1d by a factor of 2 and in their L2 by a factor of 3, so the levels found tell the kind.
3. Moved between cores of the same kind.  The hierarchy is the same, but the private levels of the new core, and its L2 if the cluster changes, hold none of the tool's blocks.  Their refill only delays the loads that follow, so it is stolen time.
4. Moved between the kinds of core.  Chunks of one size see different hierarchies, and the times of a size come from two models.  No theory of one hierarchy covers that, and the levels found may mix the two kinds.
5. On a core whose clock changes.  The costs of the levels on the core scale with its clock, and the cost of main memory does not.  A slower clock only lengthens the times, so a change of the clock is stolen time too, and the least chunk time takes the fastest.

The tool assumes the second case and treats the third and fifth as
stolen time.  It excludes the fourth by assumption, and a measurement
whose levels mix the two kinds contradicts it.  The comparison with
what the computer documents takes the kind from the L1d, which is
private to a core, and compares every level with that kind.  A shared
level, the L2 of either kind, may measure below its documented
capacity, as the shared capacity above allows.

##### Parameters

The theory leaves these to the measurement.  Each is an option of the
tool, with the default and what it gives.

| Option | Default | Gives |
|---|---|---|
| `--largest-bytes` | $2^{30}$ | the largest size $W$, which depends on the memory of the computer, and with it the largest level found in each series |
| `--sizes-per-octave` | 4 | the sizes of the ladder, from 1 page, and the resolution of the capacities |
| `--trimming` | 0.05, the least share Bai and Perron tabulate [39, 40] | at least $\varepsilon$ of the sizes beside each level, and at most $1 / \varepsilon - 1 = 19$ levels |
| `--repeats` | 3 | $r$ measurements of each size, at least 2 for the pure error |
| `--loads` | $2^{22}$ | $T$ timed loads at each size, a binomial deviation of the miss share of at most $2.4 \times 10^{-4}$ |
| `--estimator` | `least` | `least` or `median`, the estimator of the time of a repeat from its chunks |
| `--chunks` | 4 for `least`, 16 for `median` | $k$ chunks of each repeat, a bias of the least of at most 0.36 % at 4 |
| `--documented` | none | a documented level, `KIND:cache:BYTES` or `KIND:tlb:ENTRIES`, with `:shared` for a shared one, repeated for each level |
| `--core` | none | the kind of core the system guarantees the tool runs on |
| `--exclusive` | off | the system guarantees that no other program runs, so a shared level is compared as a private one |

##### The number of levels

A level counts only when it improves the fit significantly at the
significance level divided among the candidates searched, as in the
breakpoints above.  The trimming $\varepsilon$ of Bai and Perron [28]
gives the least share of the sizes beside each breakpoint, so at most
$1 / \varepsilon - 1$ levels fit among the sizes.  A level's place in
a series is the $x$ at which it fills there.  A level is searched only
where, in at least one series, its place has $\varepsilon$ of the
sizes below it and above it, and $\varepsilon$ of the sizes between it
and the place of every other level there.

##### The fit

1. A capacity is a parameter of the fit, as $\psi$ is in Muggeo's segmented regression [16].  Under uniform loads the miss share $1 - C / N$ depends on $C$ at every size past it, so a capacity between two sizes does not fit as either does.  The fit searches the geometric means of neighbouring sizes as places, which are the candidates the significance level is divided among, and then minimizes the squares over the capacity between the candidates beside the best, by golden section search on its logarithm.
2. The kind and $K$ are discrete, so the capacity is minimized for the best candidate of each kind and $K$, and the least of those is the best.
3. Every cost is at least 0, since misses cost time.  A level whose cost would be negative is not fitted.  The descriptor costs follow from the levels rather than being searched, so they are constrained: the least squares with them at least 0 is the least of the fits over the subsets of the descriptor terms whose costs are all at least 0, since the minimum under the constraints is the unconstrained minimum over the terms whose costs it leaves positive [41].
4. A miss share is computed as the expected excess $\operatorname{E}(X - a)^+$, not as 1 minus a hit share, so that a small miss share is exact.  A miss share left by rounding, about $10^{-16}$, would take a cost of about $10^{14}$ in the fit.
5. The interval of a capacity is where the squares, with the other levels at theirs, stay within those of the best times $1 + F / (n - p)$, found by bisection on the logarithm of the capacity [25].

##### The comparison with what the computer documents

The tool compares the levels it finds with the levels the computer
documents, given as options, and reports each comparison.  What a
system can guarantee is given to the tool, and what it cannot is left
to the theory above.

1. A documented level is of a kind of core, a cache of bytes or a TLB of entries, and private to a core or shared.  The documented levels of each kind of core are its smallest, and undocumented levels lie beyond them, as the system level cache of the M1 Max does.  So the caches found, in order of their bytes, pair with the documented caches of the kind in order, and the TLBs with the TLBs.  A found level beyond the documented ones is reported and not checked, and a documented level without a found one is a failure.
2. Without a given kind of core, the kind is the one whose smallest documented cache lies in the interval of the smallest cache found, the second case of "The core".  If no kind does, or more than one does, the kind is not identified, which is a failure.  With a given kind, the first case, every level is compared with that kind.
3. A private level passes when its documented size lies in the interval of the level found.  A shared level passes when its interval does not lie wholly above its documented size, since other programs may hold part of it.  When the system guarantees that no other program runs, a shared level passes as a private one does.
4. Every failure is reported, and the tool exits with a failure if any comparison fails.  Without documented levels the tool compares nothing.

##### Tests of the theory

1. Simulated caches, fully associative and set-associative, with least recently used, first-in first-out and random replacement, with and without colored pages of random frames, take the addresses of the pairs and of the uniform loads.  Their misses must match $m(s)$, $1 - \min(1, C / N)$ and $1 - \operatorname{E} h(N)$ within the binomial deviation of the loads.
2. Times made from the model with known levels, kinds, associativity and noise must give back each parameter within its interval, and levels in noise alone no more often than the significance level.  The simulated caches do not walk page tables, so the descriptor term is tested only here.
3. The tool then measures the computer once with the documented levels given, and its comparison judges each level.  On the M1 Max, sysctl gives the line, 128 bytes, and the page, 16384 bytes, and for each kind of core its L1d, private, and its L2, shared: 131072 and 12582912 bytes for perflevel0, the performance cores, and 65536 and 4194304 bytes for perflevel1, the efficiency cores.  Apple does not document its TLBs or its system level cache, so their levels are reported and not checked.  A failed comparison is a failure of the theory, reported as such.
4. The L2 is checked against 12582912 bytes, not the 8 MiB a hinge found before.  That check decides whether the colored model holds.
5. macOS gives no kind of core and no exclusive use, so the comparison takes the kind from the smallest cache found and compares the L2 as shared.  A measurement whose caches belong to different kinds contradicts the assumption of one core, and shows as a failed comparison of a later level.
6. A cache appears in the page series $P / L$ times further than in the line series.  A system level cache of about 48 MiB appears at about 6 GiB there, past the largest size of 1 GiB, and in the line series where a TLB of 3072 entries of 16 KiB would.  So it is identified only if the largest size reaches its place in the page series, or no TLB shares its place in the line series.  The page series reaches a cache only if it holds at most $W L / P$ bytes, 8 MiB at the defaults on the M1 Max.  The L2, 98304 lines, appears in the page series at 1.5 GiB, so at the default largest size only the line series measures it, at 768 pages, a factor of 4 below the TLB of about 3072 entries and the system level cache.  Its check needs a largest size of at least 1.5 GiB.
7. The high word of the product must equal that of a schoolbook product in 16-bit digits, at known products and at random ones.
8. The addresses must match the definitions of the series, line $i$ and line $i \bmod G$ of page $i$.  Times with one $t_0$ must differ at one page no more often than the significance level, and times whose $t_0$ is 1.5 times larger in the page series must differ in every run.

#### Estimating B

A sweep over N cannot tell B, since only the coefficient over B
appears.  B shows when the record varies, as in the cache
measurements of Saavedra and Smith [17], who varied the stride.  A
test of random access past M moves one block for each access while a
record fits a block, so its cost per access stays flat as records
grow and rises in proportion beyond B.  The knee in `record_bytes`
estimates B.  A scan costs the same for each byte below B, so only
random access shows it.

#### Record types

`record_type` is a factor of a test in the sense of experimental
design [18], with levels for the fundamental things a computation
stores.

| Level | Type | Bytes on the M1 Max |
|---|---|---|
| byte | `std::byte` | 1 |
| word | `int`, which has the natural size the architecture suggests | 4 |
| pointer | `void*`, the machine's word | 8 |
| block of N bytes | `std::array<std::byte, N>` | N |

A container test runs once for each level, and `record_bytes` is the
type's size.  Small records put many in a block and show the
container's overhead, large ones put one in a block, and blocks of 16
to 4096 bytes find B.

#### Limits of the model

1. The ideal cache of the model is fully associative with optimal replacement.  Least recently used replacement with twice the memory moves at most twice the blocks [19], and caches are set-associative, so conflicts can add blocks.
2. Hardware prefetching hides most of the blocks of a scan, so the model predicts random access better than scans.
3. The cache-oblivious bounds assume a tall cache, M at least B squared.
4. A shared cache serves every test running at once, and the test system gives each its share.
5. A translation lookaside buffer is a level whose block is a page, and its misses can add a change point of their own.

#### Decisions

1. Terms gain levels: a term may hold a level's class past its M, zero below it.
2. `record_type` is part of `ub.hpp`, since a test needs it to run over its record types.
3. A test reports everything the model has: N, each level's M and B, the change points, M estimated from them, and the bytes a structure keeps for each record.
4. A word is `int`, the one type the standard gives the natural size of the architecture.  C++ has no type for a machine word, and the pointer is the record of the machine's word size.

## Predicted cycles

`llvm-mca` predicts the cycles per iteration of a loop on a named CPU
from its machine code [9].  LLVM 22's `llvm-mca` knows `znver4`, the
AMD Ryzen 7 7700, and `sierraforest`, the Intel Xeon 6710E.

Boost.UT provides a CMake function that compiles a benchmark's
source file for each requested x86-64 level, finds a named function in
each compiled object by its symbol, and runs `llvm-mca` on its machine
code for each requested CPU.  The function prints the predicted
cycles per call for each level and CPU, and so the theoretical
speedup of each level before any measurement.  The benchmarked
function has external linkage so that its symbol exists.  Markers in
the source would need inline assembly, so Boost.UT uses symbols
instead.

## Measurements in files

A test program run with `--benchmark tsv` writes the measurements of
every benchmark and scaling test to a file in the working directory.
The file's name is the test's name with every character other than a
letter, a digit, `.`, `_` or `-` replaced by `_`, and `.tsv`.  The
files are tab-separated values as registered with IANA [12]: a header
row of field names, then one row per sample, with fields separated by
tabs and each row ending in a line feed.  No field contains a tab, so
nothing is quoted.

The fields are the sizes of a scaling test's point, `size_1` and on,
then `sample`, `iterations`, `time_ns`, `instructions`, `cycles`,
`branches` and `branch_misses`.  The counters are empty where the
computer does not provide them.  `tsv` is the only format, and any
other fails the test.  Boost.UT reads its options only when `main`
passes its arguments to `run`, and tests run before `run` never see
them, so the tests that write files belong to a `suite`.

## Theory tests

The tests of `boost/ut/ub.hpp` are separate programs, so that a test
system can build and run them at once, or one at a time where they
would disturb each other's measurements: Boost.UT runs the tests of a
program one after another.  CTest's resource groups and locks, b2's
semaphores, Meson's benchmarks and Bazel's exclusive tests each
decide that.  `test/ut/ub_measure.cpp` tests how Boost.UT measures:
the sampler, the statistics and the fitting on values whose class is
known exactly, the sizes and the memory.  `test/ut/ub_theory.cpp`
checks the measurements against computations whose complexity theory
gives, and fails if the scaling tests do not pass their bounds.  One
program for each standard header measures the operations whose
complexity the standard states: `ub_vector`, `ub_deque`, `ub_map`,
`ub_unordered_map`, `ub_algorithm`, `ub_cstdlib` and `ub_numeric`.

`ub_theory` holds simple loops.

1. Loops 1 to 5 deep, N each, linear, quadratic, then `power{3}`, `power{4}` and `power{5}`.
2. A loop halving N, logarithmic, and a loop while $j^2 < N$, `power{0.5}`.
3. A triangular loop, j below i below N, quadratic.
4. A halving loop inside a loop over N, and the harmonic loop, j stepping by i up to N for every i up to N, both linearithmic.  The harmonic loop takes N times the harmonic number of N steps, about $N \ln N$.
5. A loop while $j^2 < N$ inside a loop over N, `power{1.5}`.
6. Four nested loops over four sizes, the product of the four.
7. Two nested loops over two sizes around a loop halving a third, linear in the two and logarithmic in the third.

The programs of the standard headers hold operations whose complexity
the standard states.

1. N calls of `push_back` on an empty `std::vector` and on an empty `std::deque`, each amortized constant, linear.
2. `std::ranges::lower_bound` on a sorted vector, logarithmic.
3. `std::map::find`, logarithmic, and `std::unordered_map::find`, constant.
4. `std::ranges::make_heap` of a shuffled vector, linear.
5. `std::ranges::sort` and `std::qsort` of a shuffled vector, linearithmic.
6. `std::accumulate` over 32 MB to 1 GB, linear, tagged `long`.

Their inputs come from `boost::ut::ub::inputs`, made before anything
is timed and named after the models of average-case analysis whose
theory each test checks.  `std::ranges::make_heap`, `std::ranges::sort`
and `std::qsort` take `random_permutations`, the random permutation
model, at least $2^{20}$ elements in all and at least one permutation.  A
timed call copies the next one into a buffer allocated beforehand,
since the operations rearrange it.  Rearranging the same order every
call let the branch predictor learn it at small N.  On an Apple M1
Max, libstdc++'s `std::ranges::sort` then took 0.66 ns per $N \log N$
step up to N = 1024 and 2.35 ns from 4096.  The inputs' random numbers
take the seed `--rng-seed` gives, or one from the clock, which each
scaling test reports so that a run can be repeated.

The innermost loop bodies take a step, 16 dependent multiply-adds, a
constant block of work that no compiler can replace by a formula and
whose cost does not depend on memory.  The step makes the count of
steps decide the time rather than the loops' own control, whose cost
per iteration is not constant.  With a single multiply-add inside, the
time each further halving added to a halving loop varied from 2.6 to
8.1 ns in an unoptimized build on an Apple M1 Max, and from 0.32 to
0.58 ns in an optimized one.  With 16 it was 1.4 ns and 0.96 ns per
multiply-add throughout.  Increments of a `volatile` counter do not
do either.  A 2-deep loop of them took 0.6 ns per iteration at N = 256
and 1.4 ns at the other sizes, and the test failed in 5 runs of 10.

The lookups look up keys made before anything is timed, in a
container built by inserting its keys in random order, the random
permutation model of Knuth [30].  Inserted in increasing order, the
nodes of a `std::map` lie in memory in the order of their keys, so the
last steps of a search stay in a few blocks and pages, which no other
order of insertion gives.  `std::map::find` and
`std::unordered_map::find` take
`successful_searches`, Knuth's successful searches with every key
equally likely: every key of the container, in a new random order for
each pass, as many searches as keys but at least $2^{20}$ and at most
$2^{26}$, after one pass over every key before anything is timed, so that
the lookups that are timed find the container as in a steady state.
Fewer lookups would repeat an order the branch predictor learns: one
order of 16 to 1024 keys let `std::map::find` take 2.5 to 6.5 ns on an
Apple M1 Max, against 10.5 to 33.5 ns over $2^{20}$ lookups.  More would
take more memory than the container.  `std::ranges::lower_bound`
searches `uniform_order_statistics`, sorted uniform deviates, for
`uniform_deviates`, any of which may fall between them, after one pass
over the deviates.  The deviates are almost never in the container,
and that leaves the average as it is.  `lower_bound` takes the same
number of steps whether or not it finds a member, and a deviate falls
in each gap between the order statistics with the gap's width, whose
mean is the same for every gap, so every search path is equally
likely.  A test only
measures, so the lookups are independent of each other, and a computer
may run several at once.

`std::accumulate` is linear only beyond the last-level cache, where
memory bandwidth gives every element the same cost.  On the M1 Max,
whose L2 holds 12 MB, it took 0.047 ns per element up to 4 MB and
0.065 ns from 16 MB, and grew faster than linearly between.  The test
starts at 32 MB and sums the start of one 1 GB buffer at every point.
Telling N from $N \log N$ needs sizes over a factor of about 3000, and
32 MB to 1 GB is a factor of 32, so the test cannot decide and runs
only on request.

### Results

Built with clang in an optimized build on an Apple M1 Max, with the
sizes going the whole way, the tests took about 7.5 min.  Every test
of `theory` passed but the four nested loops, whose test duration stopped
their sizes at 46 each.  Loops 1 to 5 deep took 9 to 42 sizes, the
halving loop 117, from 16 to $2^{62}$, and the slopes were 1.00 to 5.00,
1.08 to 1.09 for $N \log N$ and 0.50 and 1.50 for the square roots.  The
halving loop takes the floor of $\log_2 N$ steps, a staircase, and pairs
of sizes a square root of 2 apart cost the same, 29 ns at 16 and 23.
Over 16 to 1024 it failed as logarithmic with a residual of 7.5 %,
and over the whole range it passed with 3.7 %.

`std::deque::push_back`, `std::ranges::make_heap`, `std::ranges::sort`
and `std::qsort` passed over 36 to 41 sizes up to $2^{24}$.  The lookups
and `std::vector::push_back` failed, because the time of a memory
access grows as the data leaves each cache.

| Test | N = 16 | 16384 | 524288 | 4194304 |
|-|-|-|-|-|
| `std::unordered_map::find` | 3.4 ns | 3.5 ns | 21 ns | 136 ns |
| `std::ranges::lower_bound` | 4.5 ns | 20.6 ns | 117 ns | 453 ns |
| `std::map::find` | 11.4 ns | 68 ns | 416 ns | 1112 ns |

libc++'s `std::ranges::lower_bound` took about half as long at powers
of 2 as between them, 4.6 ns at 16 and 12.2 ns at 23.  Sizes that were
all powers of 2 never showed it.  Copying a `std::string` of N
characters, the example's computation, cost about 18 ns up to 182
characters, stepped at 256, and cost 0.018 ns per character at 4096 to
5793 and 0.021 to 0.029 ns from 8192, more at powers of 2.  From 32 to
131072 characters it failed as linear with an $N \log N$ share of about
45 %, so the example has a benchmark only.

The time of an unoptimized build differs from an optimized one by a
constant factor only where both do the same work at a fixed relative
cost.  On the M1 Max the factor was 61 for `std::accumulate` at every
size and 1.54 to 1.6 for the loops, more only at the smallest N.  It
fell from 2.7 to 1.7 for the halving loop, whose entry is a large part
of a short loop, from 23 to 8 for
`lower_bound` and from 2.9 to 1.2 for `sort`, and rose from 41 to 64
for `push_back`, because cache misses and memory allocation cost both
builds the same.  Comparing the two builds' files automatically is
left for later.

## Long tests

Short benchmarks and scaling tests run everywhere.  Long ones carry a
tag and run on request.  Boost.UT runs a tagged test only when one of
its tags is requested, so
`boost::ut::tag("long") / "name"_theta(sizes, linear) = f;`
is skipped by default.  `boost::ut::skip / "name"_benchmark = f;` never
runs.  Both need `using boost::ut::operator/;`.

## Choices

Counters are not a separate literal such as `_counters`, and timing is
not a separate `_timing`.  Times and counters come from the same runs,
so separate literals would run the function twice.  Which counters
exist depends on the computer, not on the test, so `_benchmark` reports
whatever the computer provides.

The benchmark literal is `_benchmark`, the word its tests report as
their type, as `_test` is for ordinary tests.  The header is
`boost/ut/ub.hpp`, after the library's own name: μt for micro-test,
μb for micro-benchmark.

Scaling tests have literals of their own because they differ from
benchmarks.  Their function takes sizes and returns the function to
measure, they need an expected complexity, and they pass or fail.  The
three bounds have three literals, named after Knuth's notations, so
that each test states its bound in its first word.

Scaling tests take their sizes in their own options.  Boost.UT's
`|` operator registers one test for each element of a container,
while a scaling test fits all its sizes in one test.

The `llvm-mca` predictions are a CMake function, not a literal,
because they work on compiled objects rather than on running code.

## References

1. Kris Jusiak and contributors, Boost.UT, https://github.com/boost-ext/ut.
2. Martin Ankerl, nanobench reference and tutorial, https://nanobench.ankerl.com/reference.html and https://nanobench.ankerl.com/tutorial.html.
3. Google Benchmark user guide, https://google.github.io/benchmark/user_guide.html.
4. Brook Heisler, Criterion.rs, analysis process, https://bheisler.github.io/criterion.rs/book/analysis.html.
5. Catch2, benchmarks, https://github.com/catchorg/Catch2/blob/devel/docs/benchmarks.md.
6. Jiahao Chen and Jarrett Revels, Robust benchmarking in noisy environments, 2016, https://arxiv.org/abs/1608.04295.
7. Donald E. Knuth, Big Omicron and big Omega and big Theta, SIGACT News 8(2):18-24, 1976.
8. Rodney R. Howell, On Asymptotic Notation with Multiple Variables, Kansas State University, 2008.
9. LLVM, llvm-mca, the LLVM Machine Code Analyzer, https://llvm.org/docs/CommandGuide/llvm-mca.html.
10. Kalle Rutanen, Germán Gómez-Herrero, Sirkka-Liisa Eriksson and Karen O. Egiazarian, A general definition of the O-notation for algorithm analysis, https://arxiv.org/abs/1309.3210.
11. Simon F. Goldsmith, Alex S. Aiken and Daniel S. Wilkerson, Measuring Empirical Computational Complexity, FSE 2007, https://doi.org/10.1145/1287624.1287681.
12. University of Minnesota Internet Gopher Team, Definition of tab-separated-values (tsv), IANA media type text/tab-separated-values, https://www.iana.org/assignments/media-types/text/tab-separated-values.
13. Norman R. Draper and Harry Smith, Applied Regression Analysis, third edition, Wiley, 1998, the extra sum of squares and pure error.
14. Alok Aggarwal and Jeffrey Scott Vitter, The input/output complexity of sorting and related problems, Communications of the ACM 31(9):1116-1127, 1988, https://doi.org/10.1145/48529.48535.
15. Matteo Frigo, Charles E. Leiserson, Harald Prokop and Sridhar Ramachandran, Cache-oblivious algorithms, FOCS 1999, 285-297, https://doi.org/10.1109/SFFCS.1999.814600.
16. Vito M. R. Muggeo, Estimating regression models with unknown break-points, Statistics in Medicine 22(19):3055-3071, 2003, https://doi.org/10.1002/sim.1545.
17. Rafael H. Saavedra and Alan Jay Smith, Measuring cache and TLB performance and their effect on benchmark runtimes, IEEE Transactions on Computers 44(10):1223-1235, 1995, https://doi.org/10.1109/12.467697.
18. Catherine C. McGeoch, A Guide to Experimental Algorithmics, Cambridge University Press, 2012.
19. Daniel D. Sleator and Robert E. Tarjan, Amortized efficiency of list update and paging rules, Communications of the ACM 28(2):202-208, 1985, https://doi.org/10.1145/2786.2793.
20. Philippe Flajolet and Mordecai Golin, Mellin transforms and asymptotics: the mergesort recurrence, Acta Informatica 31(7):673-696, 1994, https://doi.org/10.1007/BF01177551.
21. Thomas H. Cormen, Charles E. Leiserson, Ronald L. Rivest and Clifford Stein, Introduction to Algorithms, third edition, MIT Press, 2009, section 17.4, dynamic tables.
22. Hao Che, Ye Tung and Zhijun Wang, Hierarchical web caching systems: modeling, design and experimental results, IEEE Journal on Selected Areas in Communications 20(7):1305-1314, 2002, https://doi.org/10.1109/JSAC.2002.801752.
23. Song Jiang and Xiaodong Zhang, LIRS: an efficient low inter-reference recency set replacement policy to improve buffer cache performance, SIGMETRICS 2002, Performance Evaluation Review 30(1):31-42, https://doi.org/10.1145/511399.511340.
24. Jerome H. Friedman, Multivariate adaptive regression splines, Annals of Statistics 19(1):1-67, 1991, https://doi.org/10.1214/aos/1176347963.
25. Douglas M. Bates and Donald G. Watts, Nonlinear Regression Analysis and Its Applications, Wiley, 1988.
26. Yi-Ching Yao, Estimating the number of change-points via Schwarz' criterion, Statistics and Probability Letters 6(3):181-189, 1988, https://doi.org/10.1016/0167-7152(88)90118-6.
27. Robert B. Davies, Hypothesis testing when a nuisance parameter is present only under the alternative, Biometrika 64(2):247-254, 1977, https://doi.org/10.2307/2335690.
28. Jushan Bai and Pierre Perron, Estimating and testing linear models with multiple structural changes, Econometrica 66(1):47-78, 1998, https://doi.org/10.2307/2998540.
29. Andy Georges, Dries Buytaert and Lieven Eeckhout, Statistically rigorous Java performance evaluation, OOPSLA 2007, 57-76, https://doi.org/10.1145/1297027.1297033.
30. Donald E. Knuth, The Art of Computer Programming, volume 3, Sorting and Searching, second edition, Addison-Wesley, 1998, section 6.2.2.
31. Larry McVoy and Carl Staelin, lmbench: portable tools for performance analysis, USENIX 1996 Annual Technical Conference, https://www.usenix.org/conference/usenix-1996-annual-technical-conference/lmbench-portable-tools-performance-analysis.
32. Alfred V. Aho, Peter J. Denning and Jeffrey D. Ullman, Principles of optimal page replacement, Journal of the ACM 18(1):80-93, 1971.
33. W. F. King III, Analysis of demand paging algorithms, Information Processing 71, Proceedings of the IFIP Congress, Ljubljana, 1971, volume 1, North-Holland, 1972, 485-490.
34. Richard E. Kessler and Mark D. Hill, Page placement algorithms for large real-indexed caches, ACM Transactions on Computer Systems 10(4):338-359, 1992, https://doi.org/10.1145/138873.138876.
35. Michael Mitzenmacher and Eli Upfal, Probability and Computing, Cambridge University Press, 2005.
36. John L. Hennessy and David A. Patterson, Computer Architecture: A Quantitative Approach, sixth edition, Morgan Kaufmann, 2017, appendix B.
37. Arm Limited, Arm Architecture Reference Manual for A-profile architecture, the VMSAv8-64 translation table descriptors.
38. Thomas W. Barr, Alan L. Cox and Scott Rixner, Translation caching: skip, don't walk (the page table), ISCA 2010.
39. Jushan Bai and Pierre Perron, Computation and analysis of multiple structural change models, Journal of Applied Econometrics 18(1):1-22, 2003, https://doi.org/10.1002/jae.659.
40. Jushan Bai and Pierre Perron, Critical values for multiple structural change tests, Econometrics Journal 6(1):72-78, 2003.
41. Charles L. Lawson and Richard J. Hanson, Solving Least Squares Problems, Prentice-Hall, 1974, chapter 23, nonnegative least squares.
42. Daniel Lemire, Fast random integer generation in an interval, ACM Transactions on Modeling and Computer Simulation 29(1):3, 2019, https://doi.org/10.1145/3230636.
43. Jiahao Chen and Jarrett Revels, Robust benchmarking in noisy environments, arXiv:1608.04295, 2016, https://arxiv.org/abs/1608.04295.
44. Tomas Kalibera and Richard Jones, Rigorous benchmarking in reasonable time, International Symposium on Memory Management, ACM, 2013, pages 63-74, https://doi.org/10.1145/2464157.2464160.
45. Torsten Hoefler and Roberto Belli, Scientific benchmarking of parallel computing systems: twelve ways to tell the masses when reporting performance results, SC15, ACM, 2015, article 73, https://doi.org/10.1145/2807591.2807644.
46. Fabrizio Petrini, Darren J. Kerbyson and Scott Pakin, The case of the missing supercomputer performance: achieving optimal performance on the 8,192 processors of ASCI Q, SC03, ACM, 2003, https://doi.org/10.1145/1048935.1050204.
47. Dhruba Chandra, Fei Guo, Seongbeom Kim and Yan Solihin, Predicting inter-thread cache contention on a chip multi-processor architecture, 11th International Symposium on High-Performance Computer Architecture, IEEE, 2005, pages 340-351, https://doi.org/10.1109/HPCA.2005.27.
48. Apple, Tuning your code's performance for Apple silicon, Apple Developer Documentation, https://developer.apple.com/documentation/apple-silicon/tuning-your-code-s-performance-for-apple-silicon.
49. Frank R. Hampel, A general qualitative definition of robustness, Annals of Mathematical Statistics 42(6):1887-1896, 1971, https://doi.org/10.1214/aoms/1177693054.

### Unchecked references

The bibliographic details of the references above were checked
against the DOI registry, the publishers' pages or library records.
These claims and details were not checked against the sources'
texts, and must be before the document is final.

1. [17] Saavedra and Smith: that they measure the block and capacity of caches and TLBs with strided loads over arrays of varying size is confirmed only by secondary sources.
2. [18] McGeoch: the book's details and its treatment of randomized order in experiments are not checked.
3. [19] Sleator and Tarjan: the bound for least recently used replacement with twice the memory is not located by theorem or page.
4. [20] Flajolet and Golin: the subtitle, the mergesort recurrence, is not confirmed on the publisher's page.
5. [21] Cormen, Leiserson, Rivest and Stein: section 17.4 as dynamic tables is not confirmed.
6. [22] Che, Tung and Wang: the approximation named after them is attributed by later papers, and is not located in the paper.
7. [23] Jiang and Zhang: the paper says least recently used replacement mistakenly evicts the blocks a loop slightly larger than the cache needs next, and that its hit rate is almost 0 % there.  That every access misses is the case of an exact cycle, derived here and not stated there.
8. [25] Bates and Watts: the chapter of the F-based intervals is not located.
9. [27] Davies: the last page, 254, is not confirmed.
10. [29] Georges, Buytaert and Eeckhout: the definition of steady state is not located by section.
11. [30] Knuth: random binary search trees and their average search cost are not located by page in section 6.2.2.
12. [33] King: the paper's text was not reached, so that it analyzes demand paging under the independent reference model is not confirmed.  Its details come from the references of a later paper.
13. [34] Kessler and Hill: only the abstract was read, which reports that arbitrary placement of pages causes conflicts that careful placement avoids.  The binomial model of colors in "The capacity of a level" is derived here, not taken from the paper.
14. [36] Hennessy and Patterson: the section of appendix B on the average memory access time of several levels is not located.
15. [37] Arm: the section of the manual on 8-byte descriptors and the 16 KiB granule is not located.
16. [38] Barr, Cox and Rixner: that the caches hold page table entries like other data is from secondary summaries, and the pages are not given.
17. [39], [40] Bai and Perron: the tables of critical values for each trimming, and the most breaks each allows, were not read.
18. [41] Lawson and Hanson: the details and the chapter were not checked.
19. The associativity of the M1 Max caches and the entries of its TLBs are not documented by Apple, so the theory does not rely on them.
20. [43] Chen and Revels: sections I to IV-C were read, and sections V and VI were not.  The model of non-negative delays and the least time as the estimator are from sections III-A and IV-B.  The paper notes that the timer error is not one-sided.
21. [44] Kalibera and Jones: only the abstract was read.  That it separates the variation of each level of repetition is from the abstract, and the model is not located.
22. [45] Hoefler and Belli: only the abstract was read.  The rules on stating statistics with their assumptions are not located.
23. [46] Petrini, Kerbyson and Pakin: only the abstract was read.  That interference of the operating system dominates is from the abstract and secondary sources.
24. [47] Chandra, Guo, Kim and Solihin: only the title, the venue and the pages were checked.  That they predict the share of each thread from profiles of the threads is not confirmed in the text.
25. [48] Apple: the page was read only through search summaries.  That the quality of service class steers threads between the kinds of core, and that the user-interactive class emphasizes performance, are from those summaries.
26. [22] Che, Tung and Wang: the shared cache of several programs, with the blocks of the others as more blocks in the sum, is derived here from the approximation, not taken from the paper.
27. The bias of the least of $k$ chunks is derived here from the binomial deviation and the expected largest of $k$ normal deviates, not taken from a source.
28. [49] Hampel: the paper's text could not be read.  That it defines the breakdown point is from secondary sources, and that the median's is $1 / 2$ is not located in it.
29. The pairing of documented and found levels in order of their bytes rests on the assumption that the documented levels are the smallest of each kind, which holds for the M1 Max and is not taken from a source.
