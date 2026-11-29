# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).

## [Unreleased]

### Added

- `clboss-dns-seed=<hostname>` adds a DNS seed to take first
  connections from, next to the built-in ones.  It can be given more
  than once, and works on any network.  (#353)

### Fixed

- DNS seeding works again.  The seed list had been empty since
  v0.16.0, when both seeds stopped answering, so CLBOSS logged
  `No known seeds for this network` and never seeded by DNS.  Mainnet
  now seeds from `nodes.lightning.wiki` through 1.1.1.1 and 8.8.8.8,
  and every seed is queried by its BOLT 10 name,
  `_nodes._tcp.<seed>`; the live seeds give no records for the bare
  name through some resolvers.  (#353)

## [0.17.4] - Unreleased

### Upgrading from 0.17.3

- Upgrade the `xrebalance` plugin to v0.4.11 or later.  v0.4.11 has
  a security fix, and the README now names it as the minimum version.

### Added

- `clboss-swap-providers` lists the swap services to use in place of
  the built-in ones, as comma-separated API roots; each must serve the
  Boltz API v2 for reverse swaps.  A service no longer listed is
  still run until its swaps in flight are over, and takes no new
  one.  A list that does not parse starts no new swap rather than
  use the built-in services.  It can be changed with `setconfig`.
  (#160)
- `clboss-swap-max-provider-fee-ppm` limits what a swap service may
  take for a swap, in parts per million of the amount sent; a
  quotation above it is not taken, and neither is a swap whose terms
  or amount at creation exceed it.  The default is 20000, 2%; nothing
  limited it before.  A small swap can cost more than that while
  onchain fees are high, and is then not made.  Each refusal is logged
  as a warning.  A negative value sets no limit.  It can be changed
  with `setconfig`.  (#409)
- `clboss-swap-selection` chooses among the services that quote for a
  swap: `best-rate` takes the lowest fee, `random` any with equal
  chance, and `weighted`, the default and the behavior until now,
  is random but favors lower fees.  It can be changed with
  `setconfig`; any other value is refused, with a warning in the log.
- SATS Routing (`satsrouting.exchange`) is a built-in swap service on
  mainnet, next to `boltz.exchange`, by its clearnet and its Tor
  endpoint.
- Middle Way (`middle-way.space`) is a built-in swap service on
  mainnet, by its clearnet and its Tor endpoint.
- `clboss-set-price-level nodeid level` sets the center of a peer's
  price level, the factor on its channel fee that CLBOSS finds by
  trial.  A round of trials that earned nothing leaves the center
  where it is, so a center that had risen until nothing was
  forwarded stayed there.  The command starts a new round around the
  level given, with that level in effect first, and sets the channel
  fee at once.  The level is a whole number from -50 to 50.

### Fixed

- On Core Lightning v26.12 a channel candidate could be measured as
  having no capacity at all.  `getroutes` there answers with code 215
  or 220, not 205, when the channels of the source or of the
  destination hold less in total than the amount asked for.  The
  capacity estimate took those codes for a failed call: it logged an
  error and reported zero, where it should have gone on to try smaller
  amounts.  It now reads them as it reads 205 (#387).
- CLBOSS built with GCC 12.2, the compiler of Debian 12, crashed right
  after it broadcast the cooperative claim of a swap.  The claim was
  already broadcast and recorded.  That compiler, like GCC 11.3,
  mishandles a `co_await` in the condition of an `if` when the
  function declares no local variable (GCC PR 106713).  The claim
  code now takes the result into a local first (#392).
- A channel closed at the periodic check could be announced as a new
  channel.  The channel listing of that check can be requested just
  before the close and answered after it, still showing the channel
  open, and the peer was taken as newly channeled until the next
  listing ten minutes later.  With two channels to the peer, the
  listing put the closing one back, so the close of the other one
  announced no channel destruction.  A channel that a notification
  saw start closing is now not taken as open from a listing again
  (#396).
- The channel candidate preinvestigation hands the outcome of one
  connect to every batch waiting on the node, and did so one batch
  after another: a batch moving on to its next candidate held up the
  batches after it until its own next connect was done, and an error
  in one dropped the rest.  Each batch now runs on its own.  A
  follow-up from #341.
- A swap setup could be recorded under an answer the swap manager
  had stopped waiting for.  When a newaddr call or a swap service's
  answer takes more than 30 minutes, the manager asks again, and the
  old answer, if it came while the new request was out, was taken
  for the new one: a swap ran under a provider swap other than the
  one it asked for, leaving that one unpaid; a late address could go
  to the next swap in the queue; and a late failure dropped the
  current quotation.  The funds were ours in every case; the
  bookkeeping was not.  Each address request, quotation and swap
  setup now carries the round that asked, its answer carries it back,
  and an answer from an earlier round is dropped (#383).
- `contrib/clboss-channel-sizing` no longer prints a peer's figures on
  each of the peer's channels.  Balance samples and the earnings
  record are per peer, so a peer with two channels showed the same
  MinLoc, NetEarn, Fill and Drain on both rows, and the Shrink rule
  compared the peer's MinLoc with one channel's capacity: a 1M
  channel holding 280k sat on our side read a MinLoc of 1.4M and was
  put in Shrink to be closed.  MinLoc is now the least the summed
  samples prove the channel held, the peer's lowest sum less the
  other channels' capacity, which never exceeds the channel's own
  capacity.  NetEarn, Fill and Drain are split over the peer's
  channels by each one's share of the peer's forwarded volume and
  marked `~`.  A peer with one channel reads as before (#382).
- A swap whose preimage was already revealed could be paid twice.
  The Boltz invoice is a hold invoice, so its payment stays pending
  until the provider settles, which it can only do after our reveal.
  A swap still pending at the timeout was shrunk and retried, and a
  payment failing after the reveal was retried the same way, each
  paying a second swap for the same need.  SwapManager now records
  the reveal in the same database transaction that stores it, treats
  a revealed swap as paid at the timeout, gives it up only at the
  claim horizon, and does not retry a failed payment after the
  reveal.  The record holds across a restart, and the failure is
  logged as a warning once, then at debug level (#381).
- While the node could not reach the Internet, for example while Tor
  could not build circuits, every RPC command of the node could hang
  for about two minutes, and again every few minutes after that.
  CLBOSS takes the `rpc_command` hook, so `lightningd` holds each
  command until CLBOSS answers, and CLBOSS read its input in the
  thread pool that its modules use for blocking work.  The
  connectivity check connects to its 24 servers at once, and each
  connect blocks until it times out, by default 120 seconds through
  Tor; the connects took every thread, and the input waited behind
  them.  CLBOSS now reads its input in a thread of its own.
- The active prober probed with an amount of 0 when the node's side
  of the channel to the peer had nothing to send, as on a channel the
  peer opened that has forwarded nothing yet.  `getroutes` refused
  that amount for every trial destination, so the probe made those
  calls and measured nothing.  Such a peer is now not probed, and a
  line at info level says so.

### Credits

Thanks to the contributors to this release:
- @chrisguida: the options that list the swap services and choose
  among them (#380), SATS Routing and Middle Way as built-in swap
  services (#385, #403), the fee limit applied to the swap that is
  created (#402), and the fix for the crash after a cooperative
  claim on a build with GCC 12.2 (#392).
- @vaibhavdabas16: the per-channel figures in
  `contrib/clboss-channel-sizing` (#394), the round identifier on
  the swap manager's requests (#395), the fix for a closed channel
  announced as a new one (#396), and the batches of the channel
  candidate preinvestigation that now run on their own (#397).
- @Mohil-Ahuja: the fix for a swap that could be paid twice after
  its preimage was revealed (#381); also ran these changes on a
  signet node and reported two faults fixed here: a refused
  `clboss-swap-selection` value logged as an error, and the active
  prober probing with an amount of 0 (#414, #415).
- @sebsgent: reading the input in a thread of its own, which ends
  the hangs of RPC commands while the node cannot reach the
  Internet (#410).
- @gavatron1010: asked for swap services other than Boltz (#160).
- @tsjk: runs the signet swap backend that the swap changes were
  tested against.

## [0.17.3] - 2026-11-17: "Swapping in the Dark"

### Upgrading from 0.17.2

- Finish or wait out any swap in flight before upgrading, and before
  downgrading again.  The swap table gains ten columns on first
  use, and a swap created by one version cannot be claimed by the
  other, so it ends at its timeout and the payment fails back to the
  node.  The `Boltz::Service` log lines show one in flight.  Earlier
  releases still run on the upgraded database.

### Changed

- Boltz swaps use the provider's API v2 with taproot lockups: the swap
  is created at `/v2/swap/reverse`, polled at `/v2/swap/{id}`, quoted
  from the v2 pairs, and claimed cooperatively with one MuSig2 key-path
  signature, or through the claim leaf with our own signature and the
  preimage when the provider does not co-sign.  Before paying, the setup
  writes both tapscript leaves itself and accepts the provider's only
  when they match byte for byte.  The claim waits until our own node has
  the lockup three blocks deep, is recorded before the preimage is sent,
  is replaced when the going feerate rises above its own, and is tracked
  in our own blocks until the lockup is spent, whatever the provider
  reports; a spend that does not pay us is logged as the loss it is.
  The API v1 code is gone; the v1 table column `redeemScript` stays,
  empty, beside the new `claimScript`, `refundScript`, `refundPubkey`,
  `createdHeight`, `lockupSearchedHeight`, `spendSearchedHeight`,
  `preimageRevealed`, `lockupTx`, `claimTx` and `claimFeerate` (#254).
- The vendored libsecp256k1 moves from 0.3.2 to 0.6.0, which carries
  the MuSig2, extrakeys and schnorrsig modules that taproot swaps
  need.

### Fixed

- A Boltz endpoint answering with something other than JSON, such
  as an HTML error page or an empty body, surfaced as an unhandled
  "Parse error near character '<'" with a backtrace and no hint of
  which request failed, and a `feerates` response without the
  opening estimate failed the same way.  The connection now reports
  a parse failure or a missing result as an API error naming the
  endpoint, the handlers log that text with the response, and the
  fee lookup warns and falls back to 2000 perkw (#269).
- C++ exceptions are unwound by libgcc's unwinder on Debian and
  Ubuntu builds.  Those distributions build libunwind with its own
  exception unwinder, and with `-lunwind` ahead of libstdc++ on the
  link line it took over every throw in CLBOSS and its tests, which
  made `make check` fail under valgrind.  The build now links
  libgcc_s explicitly ahead of libunwind.
- A swap whose newaddr or swap-provider conversation died
  mid-flight could wedge SwapManager for the process lifetime:
  the flag serializing each processing loop was only cleared when
  the loop's queue drained, and the response that would have
  advanced it sometimes never arrives.  The periodic tick now
  restarts a loop whose current request has had no answer for
  30 minutes; the previous remedy was restarting Core Lightning.
- A swap invoice from the provider was paid as received.  The
  payer now checks the decoded invoice against the swap: the
  payment hash must be of the preimage CLBOSS generated and the
  amount must be the one the provider was asked for; any other
  invoice is logged and left unpaid.  Before this check, anyone
  able to impersonate the provider's HTTPS endpoint, for example
  with a certificate issued under a compromised certificate
  authority, could have had CLBOSS pay an invoice of their
  choosing for the swap amount (#329).
- With two or more channels to one peer, the fee modifier by
  balance read only the first live channel, applied the multiplier
  it derived to all of them and recorded that one channel's balance
  as the peer's.  It now sums our balance and the capacity over
  the peer's live channels, so the multiplier reflects the whole
  position and the balance samples `PeerTrackRecord` and the
  contrib tools read are the peer's (#352).
- With two or more channels to one peer, the active prober sized
  its probe from the first live channel listed, which could be the
  smaller one.  It now probes through the channel with the most to
  spend; the probe names that channel, so its amount stays within
  one channel (#352).
- `clboss-auto-close` on a peer with more than one channel issued
  `close id=<node>`, which lightningd refuses ("Peer has multiple
  channels"); the error was logged and the close retried every
  cycle.  It now closes each closable channel by channel id
  (#352).
- `contrib/clboss-channel-sizing` reads a peer's balance history
  recorded before 0.17.3 against the one channel it describes.  Those
  samples carry the first channel's balance and capacity, not the
  peer's sum, and the tool apportioned them over all of the peer's
  channels, so a peer that opened a 5M channel beside a 1M one showed
  the 1M channel at several times its real turns.  When the newest
  sample's total is not the peer's summed capacity, the channel whose
  capacity matches reads the samples and the peer's other channels
  read as young (#352).
- A new signet node can find peers again.  Signet has no DNS seed, so
  the hardcoded seeds are the only way in, and all four of them had
  stopped accepting connections; they are replaced with seven nodes
  that accept them.

### Credits

Thanks to the contributors to this release:
- The contributor who sent the API v2 draft: the first version of
  the Boltz API v2 code, with taproot reverse swaps and MuSig2
  claims (#254).
- @Mohil-Ahuja: the three fixes for several channels to one peer
  (#368, #371, #369), the balance-sample fix in
  `contrib/clboss-channel-sizing` (#378) and the replacement signet
  seeds (#379).
- @Amperstrand: reported that a swap invoice was paid without a
  check of its payment hash (#329).
- @tsjk: runs the signet swap backend that the swap changes were
  tested against.

## [0.17.2] - 2026-10-19: "Lost in the Flow"

### Added

- `contrib/clboss-recent-earnings --group` arranges the rows in three
  groups, each sorted by net earnings: balanced, fills (peers the
  rebalancer mostly topped up) and sources (peers it mostly drew
  from).
- `contrib/clboss-earnings-history` accepts a short channel id as the
  peer argument, as well as a node id or an alias.
- `contrib/clboss-channel-sizing` shows which channels want more
  capacity on our side and which carry capital that never moves, from
  CLBOSS's balance samples and CLN's forwards.  Rows are grouped as
  Grow, Shrink, Spent, Right-sized, Liquidity-limited, Too young and
  Little or no traffic, with a proposed splice amount and what holds
  each row back.  Experimental and work in progress: the groups and
  the proposed changes are a reading of the data, not a
  recommendation; the tool ships to show the direction and to collect
  feedback.

### Changed

- The six remaining startup-only options are dynamic:
  `clboss-min-onchain`, `clboss-min-channel`, `clboss-max-channel`,
  `clboss-auto-close`, `clboss-zerobasefee` and
  `clboss-min-nodes-to-process` change at runtime with
  `lightning-cli setconfig`, so every CLBOSS option except
  `clboss-skip-cln-version-check` does.  A `setconfig` value that
  the startup validation would have adjusted (an amount below its
  floor, a channel-size pair the planner cannot use) or cannot
  parse is refused with the reason, so the value `lightningd`
  persists is always the one in effect; the startup path keeps
  forcing such values, so existing configuration files still load.
  An unknown `clboss-zerobasefee` word, which used to mean `allow`
  silently, now keeps the current setting and logs a warning.
- The contrib scripts show a peer's newest short channel id in place
  of its node id when the peer has no alias.
- `contrib/clboss-routing-stats` keeps a channel awaiting splice
  lock-in in its table; the channel forwards until the splice locks
  in.
- `contrib/clboss-recent-earnings` prints PPM values with underscore
  separators, like the amount columns.
- `contrib/cln-plugin-bounce` is the plain bounce again: ordered
  stops, reverse starts.  It no longer re-reads config files and
  passes edited values on the `plugin start` line; a restarted plugin
  gets the values `lightningd` holds, those read at its own startup
  as changed since with `setconfig`.  A config-file edit takes effect
  when `lightningd` restarts.  The warning about a configured option
  that a newly installed build no longer registers stays, since
  `lightningd` keeps a stale configvar for it until it restarts.

### Fixed

- Timestamps and other non-integer numbers in command output keep
  their full precision.  They were printed with six significant
  digits, so `clboss-status` showed a `now` of 1721640000 beside a
  `now_human` of 08:29:41.  Issue #224.
- The channel creator no longer logs an error for a candidate without
  a node_announcement, or whose only address is of type `dns`; both
  count as having no address for IP binning.  Issue #257.
- CLBOSS again keeps at most three connections to peers without
  channels.  Since 0.13.2 the peer list came from `listpeerchannels`,
  which has no entry for a peer without a channel, so the limit never
  applied and every channel candidate that was tested for uptime
  stayed connected.  With CLN 26.06.8, which shares connectd's CPU
  budget across connected peers, those lingering candidates made its
  per-peer throttle trip on real channel peers.  The peer list now
  takes those peers from `listpeers` (#355).
- The uptime test of a channel candidate no longer leaves a
  connection behind: it disconnects after a successful connect, and
  a candidate that is already connected counts as online without a
  connect (#355).
- The channel creator checks `listpeerchannels` again right before
  `multifundchannel`.  A plan takes minutes to make and to connect
  for, and a planned peer could get a channel with us in that time
  (an inbound open, a manual one); it would then have been funded a
  second time.
- The channel creator runs one creation cycle at a time.  Onchain
  funds are announced on every block, and a cycle can outlast the gap
  between two blocks, so a second cycle could plan the same funds for
  the same peers.
- With two or more channels to one peer, closing one of them no
  longer announces the peer's channel as destroyed while another
  is still open, which archived its complaint history, reset its
  channel age and flushed its fee state.  The create/destroy
  monitor now tracks open channels per channel id (#354).
- A cooperative close no longer reports the peer as destroyed,
  re-created and destroyed again: the create/destroy monitor's
  ten-minute reconciliation uses the same rule as its notifications,
  so a channel shutting down does not make the peer channeled again
  (#366).
- Two finders proposing the same node at the same time no longer
  lose a batch.  The preinvestigator kept one in-flight case per
  node, so the second batch overwrote the first and its remaining
  candidates were never proposed.  It now keeps every case waiting
  on a node, runs one connect for the node, and hands the outcome to
  all of them.
- The dowser measures the flow a candidate can reach over several
  paths instead of answering one fixed probe.  `getroutes` is
  all-or-nothing at the amount asked, so a single probe at the
  largest channel size reported no flow for every candidate whose
  reachable flow fell between the smallest and the largest channel
  size, and such a candidate was never funded.  The search tries the
  full amount first, then brackets and halves down to a
  thirty-second of it; the channel creator passes its minimum
  channel size as the smallest flow worth measuring.  A `getroutes`
  failure other than "no route" is logged as an error; before, every
  error was read as no flow.

### Credits

Thanks to the contributors to this release:
- @Mohil-Ahuja: the create/destroy monitor's per-channel liveness
  (#365) and its reconciliation by the monitor's own rule (#367).
- @johngribbin: reported the wrong human-readable dates in
  `clboss-status` (#224).
- @tsjk: reported the candidate whose only address is of type `dns`
  (#257), and the gossip-only peers CLBOSS kept connected (#355).
- @Amperstrand: the preinvestigator's one connect per node for
  concurrent cases (#341) and the dowser's search for the flow
  reachable over several paths (#342).

## [0.17.1] - 2026-10-07: "Waitin' on a Sunny Day"

### Changed

- The XRebalancer grant now fades out as a side's real forwarded
  volume grows.  The credit is assumed earned on
  `clboss-xrebalance-grant-weight` percent of the peer's capacity
  (new dynamic option, default 25, both sides; it was a whole
  capacity-turn), and real forwards replace it one for one: a side
  with no record reads exactly `clboss-xrebalance-grant`, at half
  the weight the rate is half grant and half record, and from the
  weight on the side reads its own record alone (#339).

### Fixed

- A total peer blackout (lightningd started with `--offline`, Tor
  down, a firewall) no longer demerits every peer or counts as
  CLBOSS uptime; with `clboss-auto-close` it could close channels
  as the peers came back.  CLBOSS also honours `--offline` itself:
  it no longer connects to peers, tests channel candidates, or
  opens channels while the flag is set, since an explicit connect
  used to go through and defeat both the flag and the guard (#346,
  #347).
- Channel-candidate selection by popularity now samples with A-ES
  (Efraimidis and Spirakis) instead of an A-Chao variant that
  omitted the reservoir-size factor m: selection was
  arrival-order-dominated, and an overweight item could still be
  evicted by later arrivals.  The popularity finder now shares
  `Stats::ReservoirSampler` with the other finders instead of a
  drifted inline copy (#343).
- Backing up a live `data.clboss` with `sqlite3 .backup` or `.dump`
  could kill CLBOSS, and `lightningd` with it when CLBOSS is an
  important plugin: a write that found the file read-locked failed
  at commit, and that failure was thrown from a destructor, which
  ends the process.  The connection now waits up to ten seconds for
  a lock, as `lightningd` does for its own database; a commit that
  still fails is reported to the caller as an error, and the sendpay
  hook path logs it and carries on.  The README gains a backup note
  (#335).
- The channel creator could open a second channel to a peer we
  already had one with.  Three of the four candidate finders do not
  check for an existing channel, the candidate table is swept of
  channeled peers only on the 10-minute listpeers poll, and the
  creator runs about every two minutes without a check of its own,
  so a proposal naming an existing peer could reach the planner in
  the window between sweeps.  The creator now drops such proposals
  against a fresh `listpeerchannels` before any funds are planned.
  The channel-state test the sweep relies on also counted only
  `OPENINGD` and `CHANNELD` states, so a dual-funded open in
  progress looked unchanneled; it now counts `DUALOPEND` states
  too, and no longer reads past the end of the shorter `ONCHAIN`
  (#332).
- A splice no longer reads as losing the channel.  CLN keeps a
  spliced channel open and forwarding in `CHANNELD_AWAITING_SPLICE`
  until the new funding locks in, which the create/destroy monitor
  took as leaving `CHANNELD_NORMAL`: it announced a
  `ChannelDestruction`, and a `ChannelCreation` minutes later, so
  the peer's complaint history was archived, its channel age reset,
  and the fee monitor's state for it flushed.  That state now counts
  as live.  The monitor's polling path also never reported a
  destruction: peers that had gone were appended to the creations
  list (#344).
- A channel awaiting splice lock-in (`CHANNELD_AWAITING_SPLICE`, open
  and forwarding for the hours until the new funding confirms) was
  skipped wherever channels were summed or chosen by
  `CHANNELD_NORMAL`: the node balance swapper's sendable and
  receivable totals, and the by-balance fee modder.  They now admit
  that state.  The rebalancer and the active prober keep to
  `CHANNELD_NORMAL`: the xrebalance plugin accepts only that state and
  rejects a request naming any other channel, and a probe is sized
  from a spendable balance that CLN reports for the old funding until
  lock-in.  While a splice-out is pending, CLN reports the balance of
  the old funding until the new one locks in but already admits HTLCs
  against the lower post-splice balance; the node balance swapper and
  the by-balance fee modder now deduct the pending splice-out the same
  way, so a channel awaiting a splice-out is never read as holding
  funds it no longer has (#345).
- `--clboss-min-onchain` is now floored at 30000 sat, CLN's default
  `min-emergency-msat` plus funding fees -- below that, every
  channel open fails with error 313.  A leading "-" now parses
  as 0 and is raised to the floor; "-1" previously wrapped to a
  huge number through the unsigned parse.  Other spellings,
  including a leading "+", parse as before (#340).

### Removed

- The `PeerJudge` modules (`Boss/Mod/PeerJudge/`), an earnings-based
  channel closer that was compiled in but never instantiated.  Its
  close path issued a unilateral close after 180 seconds regardless
  of whether the peer was connected, the pattern 0.16.3 removed from
  the complaints desk (#324), so wiring it up as it stood would have
  force-closed offline peers as a matter of course.  Nothing in the
  running plugin changes; the code stays in history should an
  earnings-based closer be wanted again (#336).

### Credits

Thanks to the contributors to this release:
- @Amperstrand: the `--clboss-min-onchain` floor (#340) and the A-ES
  sampling fix (#343).
- @tsjk: reported the duplicate channel open and supplied the log
  that showed it (#332).
- @daywalker90: relayed the `--offline` report from the Core
  Lightning Telegram group (#346).

## [0.17.0] - 2026-09-11: "Reason to Rebalance"

### Upgrading from 0.16.x

- Core Lightning **v26.04 or later** (v25.09 is the hard floor; see
  Changed below).
- Install the [`xrebalance`](https://github.com/ksedgwic/xrebalance)
  plugin, **v0.4.5 or later**, and load it alongside CLBOSS -- see
  "The xrebalance plugin" under Installing in the README.  Without it
  CLBOSS runs everything except rebalancing.
- Remove `clboss-max-rebalance-fee-ppm` from your configuration;
  `lightningd` refuses to start on an unknown option.
- If you ran a development build from between 0.16.x and this
  release, remove the persistent `askrene` layers it created,
  `clboss` and `clboss-xrebalance`.  This release uses only the
  `clboss-self` layer, and the old layers' node disables and channel
  updates never age out (`askrene-age` trims only constraints and
  biases), so `lightningd` would keep them indefinitely.  They only
  affect routes CLBOSS asks for itself, so removing them is safe at
  any time:

      lightning-cli askrene-remove-layer clboss
      lightning-cli askrene-remove-layer clboss-xrebalance

  `lightning-cli askrene-listlayers` shows which layers exist.
  Release builds of 0.16.x created no layers.
- Nothing else to set: the new options need no settings to start.

### Added

- A new rebalancer, **xrebalance**: circular rebalances planned from
  each peer's earnings record and executed through the external
  [`xrebalance`](https://github.com/ksedgwic/xrebalance) plugin on
  CLN's `askrene` min-cost-flow router.  Cycles run on a Poisson
  clock and are also triggered on demand when a forward drains a
  channel.  Pricing is strict by default: a cycle's fee budget
  derives from what the involved peers actually earn, tunable with
  the `clboss-xrebalance-*` options (see README).  Select with
  `clboss-rebalance-mode=<xrebalance|off>`; without the plugin
  loaded, CLBOSS idles with a log hint.

- Channel-open candidates are now ranked by their earnings **track
  record**: nodes whose previous channels earned well ("keepers")
  are funded first, unknowns next, proven underperformers last;
  within the no-record tier, peers advertising splicing are
  preferred (opt out with
  `clboss-candidate-prefer-spliceable=false`).  The new
  `clboss-track-record` command shows the verdict for any node, and
  the `clboss-candidate-*` options tune the judgment.

- Many options are now **dynamic**: settable at runtime with
  `lightning-cli setconfig`, no restart needed.  Each option's README
  entry says whether it is dynamic.  Invalid setconfig values are
  rejected with a proper error instead of being silently ignored.

- `docs/xrebalance_overview.md` explains why the built-in rebalancers
  were replaced, how a cycle is decided, and what each tuning option
  changes.

- `contrib/clboss-xrebalance-view` shows the rebalancer's view of the
  node: each channel's band and its peer's net earnings rates, raw
  (`InNetPpm` / `OutNetPpm`) and with grant and gain applied
  (`InAdjPpm` / `OutAdjPpm`, the values the driver ranks by), the
  fill and drain pools, the derived floor ladder, and the `xrebalance`
  request the widest cycle would send, as a dry-run command line.
  `contrib/cln-plugin-bounce` restarts named dynamic plugins in
  dependency order and picks up config-file edits; it applies the
  edits only after checking, against the restarted plugins, that
  every config-file option is still registered, since an option a
  new build dropped leaves `lightningd` holding a stale configvar
  that makes any optioned `plugin start` or `setconfig` crash it
  until it restarts.
  `contrib/clboss-forwarding-stats --ids` prints full node ids in
  place of aliases.

- A missing `xrebalance` plugin is reported instead of logged away:
  the first cycle that finds it not loaded logs a warning naming the
  remedies (fix the plugin, or set `clboss-rebalance-mode=off` to
  pause deliberately), the warning repeats once an hour while the
  plugin stays missing, the cycles in between log at debug, and the
  first cycle it answers again logs that it is back.  `clboss-status`
  gains an `xrebalancer` entry: the plugin state (`unknown`,
  `present`, `absent`), the time of its last answer, the count of
  consecutive failed calls, and the last error.  Before, each such
  cycle logged one info line and nothing else pointed at the cause.

### Changed

- **BREAKING**: CLBOSS now requires **Core Lightning v25.09 or
  later**, and **v26.04 or later** is the tested floor.  The probing
  subsystems build routes from the `getroutes` per-hop out-side
  fields (`node_id_out` / `amount_out_msat` / `cltv_out`): on v26.06
  and later these are read directly, and on older versions they are
  derived from the deprecated per-hop fields, which carry the same
  values one hop over.  At startup, CLN older than v25.09 is refused
  before any on-disk state is created or modified, because
  `getroutes` gained `maxparts` in v25.09 and CLBOSS passes it on
  every call (note: with `important-plugin`, a refused start stops
  lightningd itself); versions from v25.09 up to v26.04 start with a
  warning that the version is untested.  Operators running an older
  CLN that carries backports of what CLBOSS needs (askrene
  `getroutes` with `maxparts`, `xpay`) can bypass the refusal with
  `--clboss-skip-cln-version-check`.  Users on older CLN releases
  should stay on CLBOSS 0.16.x, which uses the legacy
  `getroute`/`pay` APIs that older CLN still provides.

- Channel-candidate capacity probing (the Dowser) is one `askrene`
  `getroutes` flow estimate, replacing the loop of `getroute` and
  `listchannels` calls.  The estimate is capped at
  `clboss-max-channel`, the largest channel CLBOSS would open; sizing
  between `clboss-min-channel` and `clboss-max-channel` is otherwise
  unchanged.

- Swap-out invoices are paid with `xpay` instead of the deprecated
  `pay`.  The fee cap stays at 0.5% of the amount, passed as an
  absolute `maxfee`.

- Probes exclude our own node through a persistent `askrene` layer
  named `clboss-self`, which holds only our node id; it shows in
  `askrene-listlayers` and needs no maintenance.

### Removed

- **BREAKING**: the built-in rebalancer (`JitRebalancer`,
  `EarningsRebalancer`, `InitialRebalancer`, `FundsMover`), the
  manual `clboss-movefunds` command, and the
  `clboss-earnings-rebalancer` debug trigger.  Rebalancing is now
  done by the xrebalance engine, selected with the new
  `clboss-rebalance-mode` option.  The `clboss-max-rebalance-fee-ppm` option is removed with
  it; configs still setting it must drop it or `lightningd` will
  refuse to start.
  JIT (just-in-time) rebalancing is removed deliberately: holding an
  incoming HTLC while a rebalance runs delays the whole payment path.
  The demand it served is covered by demand-triggered rebalance
  cycles, which react to observed forwards without holding HTLCs.

### Fixed

- When the channel-candidate table exceeds its cap, the hourly
  eviction now drops the most expendable candidate -- proven
  underperformers first, then no-record candidates (preferring to
  keep those advertising splice support), keepers last -- instead
  of a uniformly random victim that could cost a proven earner
  while underperformers stayed.

- Channel size options that violate the channel-creation planner's
  sizing requirement (`max-channel >= 3 * min-channel + 20000`
  satoshis) no longer crash CLBOSS on the first creation run after
  startup (#147).  The maximum is kept, since it sets typical open
  size, and the minimum is lowered to the largest fitting value,
  with a warning logged.  The creator also now skips a creation
  cycle with a log line, instead of aborting, if onchain funds
  drop below twice the minimum channel size between the decider's
  trigger and planning (#137).

- `contrib/recently-closed` accepts `--lightning-dir` and the network
  flags like the other contrib scripts; its broken import and
  `lookup_alias` call are fixed (it could not run before).

- The `XRebalancer: transfer ...` log line reported `0 part(s)` (or
  `0/0 parts`), no pending note, and no closest failure with
  xrebalance plugin v0.4.4 or later, which returns the per-part
  arrays only on request.  The line now reads the plugin's `summary`
  object -- part counts, the amount still settling, and the closest
  miss -- and falls back to the parts arrays for older responses
  (#338).

- Rebalance parts and forwards through a channel younger than the
  last ten-minute `listpeerchannels` snapshot went unattributed: the
  scid-to-peer table did not know the channel yet, and an unknown
  end dropped the whole part.  The table now learns a channel from
  CLN's `channel_state_changed` notification as soon as it carries a
  short channel id, and a part with one end still unknown is
  attributed to the end that is known (#337).

## [0.16.3] - 2026-08-18: "Tougher Than the Race"

### Security

- Fixed sibling-swap corruption in the Boltz reverse-swap claim path:
  the UPDATE persisting a successful claim had no WHERE clause, so it
  stamped every in-flight swap row as claimed and blocked sibling
  swaps at the "Already broadcasted claim tx." early exit. The update
  is now scoped to the claimed swap. Present since the file's first
  commit (2020); affected funds were recoverable after the timelock,
  no theft path. Reported by Vincenzo Palazzo. ([#325])

- Fixed a fee-budget race in `JitRebalancer`: every incoming forward
  HTLC spawned a concurrent rebalance with no per-destination guard,
  so several in-flight HTLCs toward the same depleted channel
  launched that many full-size rebalances against a stale
  expenditure budget — fees paid on each, and the recorded
  overspend then blocked legitimate JIT rebalances for that channel.
  An in-flight guard now admits one rebalance per destination at a
  time. Reported by Moin. ([#323])

- Fixed auto-close (experimental, opt-in) force-closing offline
  peers: `close` was issued with a 180-second unilateral timeout
  regardless of the peer's connection state, while one complaint
  source selects peers specifically for a low connect rate. Closes
  now wait for the peer to come online (polled every 10 minutes) and
  fall back to a unilateral close at low feerates only after a
  persisted 3-day patience window. Reported by Moin. ([#324])

## [0.16.2] - 2026-08-11: "Leak of Faith"

### Security

- Fixed a theft vector in `FundsMover` self-payments: the returning
  HTLC was settled by matching only payment hash and payment secret,
  without checking the amount. The last-hop peer relays our onion
  (and thus the secret) intact but chooses the offered amount, so it
  could settle a reduced amount, learn the preimage, and claim the
  full amount upstream. The claim now requires the exact constructed
  amount before the preimage is released. ([#322])

## [0.16.1] - 2026-08-06: "The Types That Bind"

### Fixed

- Fixed "Unhandled exception in concurrent task! Incorrect type." on
  newer CLN: the `channel_state_changed` notification for a brand-new
  channel no longer carries `old_state` (deprecated in CLN v25.05,
  absent as of v26.06), which crashed the parse in
  `ChannelCreateDestroyMonitor`. ([#321])
- Fixed `newaddr` handling for modern CLN, which no longer returns
  bech32 addresses by default: the address request now asks for p2tr.
  Previously the first swap attempt threw the same "Incorrect type."
  and silently disabled clboss-initiated swaps until restart. ([#321])

## [0.16.0] - 2026-04-21: "Darkness on the Edge of the Mempool"

### Added

- **Internal**:
  - Fee Monitor module records per-channel fee-setting context and
    statistics into SQLite (`feemon_peers`, `feemon_change_events`
    tables). ([#296])
  - C++20 coroutine support for cleaner async code. ([#272])
- **RPC**:
  - `clboss-feemon-history`: returns per-peer fee modifier history
    (baseline, size/balance/price multipliers, earnings). ([#296])
  - `clboss-feemon-peers`: returns peer node IDs with fee monitor data,
    with optional time window filtering. ([#296])
  - `clboss-earnings-history`: added "all" (by-node) aggregation mode.
    ([#292])
- **Contrib scripts**:
  - `fee-log-parser`: parses DEBUG-level logs into SQLite. ([#291])
  - `plot-fees`: plots per-peer fee time series. ([#291])
  - `plot-aggregate`: plots aggregate percentile summaries across
    peers. ([#291])
  - `plot-balance-price`, `plot-size-balance`, `plot-size-price`: fee
    modifier analysis visualizations. ([#295])
  - `feemon-validate`: validates fee monitor data integrity. ([#296])
- **Build**:
  - `install-versioned` Makefile target for fast roll-forward/roll-back.
    ([#289])
  - Code coverage reporting in CI. ([#283])
  - Clang C++20 build job in CI. ([#307])
  - Nix flake packaging improvements. ([#285])

### Changed

- `InvoicePayer` now uses CLN's native `decode` RPC instead of manual
  parsing. ([#301])

### Fixed

- `fundpsbt` deprecated integer argument handling. ([#288])
- `Initiator` module handles both old and new `listconfigs` RPC output
  formats. ([#300])
- Backtrace capture disabled under valgrind to fix `make check`
  failures. ([#279])
- Fixed duplicate earnings report sections in README. ([#277])
- Fixed outdated `setchannelfee` reference to `setchannel` in README.
  ([#290])
- Replaced deprecated `std::result_of` with `std::invoke_result_t` for
  C++20 compatibility (fixes build on FreeBSD 14+ / clang 18). ([#305])
- Added missing `#include <cstdint>` for clang strict mode. ([#307])
- Added `-lexecinfo` for FreeBSD in `configure.ac`. ([#307])
- Fixed uninitialized `ReservoirSampler::wsum` warning at `-O2`.
- Fixed crash on non-SRV DNS records (e.g. SOA) in `parse_dig_srv()`;
  removed defunct DNS seeds `lseed.bitcoinstats.com` and
  `lseed.darosior.ninja`. ([#309])

### Credits

Many thanks (!!) to contributors to this release:
- @JosephGoulden
- @lduchosal
- @raphaellueckl
- @smolting
- @tank-welder
- @ZmnSCPxj

## [0.15.1] - 2025-10-07: "Dancing in the Dark Liquidity"

### Fixed

- Fixed the release build CI workflow

## [0.15.0] - 2025-10-07: "Dancing in the Dark Liquidity"

### Added

- **RPC**:
  - Added the `clboss-feerates` command to report percentile thresholds,
    last observed feerate (perkw), and the current low/high judgment.
- **Configuration**:
  - Added `--clboss-min-nodes-to-process` to control how many nodes
    CLBOSS must know before proposing channels. Defaults: 800 (Bitcoin),
    100 (Testnet), 10 (other). Setting `-1` uses network-specific defaults.
  - Added `--clboss-max-rebalance-fee-ppm` to cap the fee for a single
    internal rebalance (honored by both JitRebalancer and
    EarningsRebalancer). Default is 1000 ppm (0.1%).
- **Contrib scripts**:
  - New `clboss-forwarding-stats` script.
  - New `recently-closed` helper.
  - New `sys_stats_report` to generate heartbeat status reports and
    append metrics (e.g., `utxo_msat`, `avail_msat`, `current_msat`,
    `avail_out`, `utxo_amount`) to a `STATS` file; includes a baseline
    checksum and appends fee data from `clboss-feerates`.
  - `clboss-earnings-history`: added `--csv-file`, `--graph-file` and
    `--bucket` (day|week|fortnight|month|quarter); estimates the last
    bucket based on remaining time.
  - `clboss-routing-stats`: added `--days` to limit the time window.
- **Docs**:
  - Updated diagrams (rebalancer flow, channel balancing orientation) and
    README/contrib docs; refreshed dependencies for contrib tooling.

### Changed

- Reduced the default `--clboss-max-rebalance-fee-ppm` from 5000 ppm
  (0.5%) to 1000 ppm (0.1%).

### Fixed

- `ChannelFinderByPopularity`: ignore our own node when sampling and
  enumerating peers ([#266]).
- Swaps: avoid blank addresses in the cache and clean any that slipped
  in; validate the initial Boltz claim destination address.

## [0.14.1] - 2024-12-05: "Hand at the Grindstone"

### Added

- **Contrib Script Enhancements**:
  - Added `--lightning-dir` option to the contrib scripts:
    - `clboss-earnings-history`
    - `clboss-recent-earnings`
    - `clboss-routing-stats`

    This allows users with non-default configurations to specify their
    `lightning-dir` when running these scripts. ([#243])

  - **Nix Support**:
    - Introduced `contrib-shell.nix` to facilitate running contrib
      scripts within Nix environments. Users can now execute
      `nix-shell contrib-shell.nix` and run any Python scripts in
      `contrib/`. ([#241])
    - Updated `contrib/README.md` with detailed instructions for
      Python dependencies installation, including a section on using
      Nix.

- **Stack Unwinding Support**:
  - Implemented `libunwind` for stack unwinding. This replaces the use
    of `backtrace()`, which is not available on Alpine Linux. This
    improves compatibility with Alpine and other systems lacking
    `backtrace()`. ([#245], [#249])
  - Replaced the use of `program_invocation_name` (only available on
    Linux) with a custom global variable to store the program name,
    improving portability to systems like FreeBSD and other Unix-like
    systems. ([#242])

- **Configurable Exception Backtrace Support**:
  - Added the `--disable-exception-backtrace` option to
    `configure`. This allows disabling the inclusion of backtrace
    information in exception wrappers. ([#256])
  - The `Util::BacktraceException` class now provides a no-op wrapper
    when exception backtraces are disabled via
    `--disable-exception-backtrace`. This ensures minimal overhead in
    configurations where backtraces are not needed. ([#256])

### Fixed

- **Build System**:
  - Fixed issues when building CLBOSS as a git submodule. ([#247], [#250])
  - Improved diagnostic messages for missing `commit_hash.h` in
    tarball builds. This helps users identify and resolve build issues
    when `commit_hash.h` is not present. ([#244]), [#251])

## [0.14.0] - 2024-09-25: "Hand at the Grindstone"

### Added

- **EarningsTracker Upgrade**: Upgraded `EarningsTracker` to a time
  bucket schema, allowing storage and access to earnings and
  expenditure data over specific time ranges. This prepares for future
  enhancements in balancing strategies based on time-based data. Note
  that this update includes automatic database schema changes;
  downgrading to previous versions will require manual database
  migration.

- **Exception Backtraces**: Added `Util::BacktraceException` which
  captures backtraces where an exception is thrown and then formats
  them for debugging when they are displayed with `what()`.  The
  backtraces are more useful if the following configuration is used:
  `./configure CXXFLAGS="-g -Og"` but this results in larger, less
  optimized binaries.

- **New Scripts in Contrib**:
  - `clboss-routing-stats`: A script that summarizes routing
    performance of channels, displaying PeerID, SCID, and Alias. It
    sorts channels by net fees (income - expenses), success per day,
    and age.
  - `clboss-earnings-history` and `clboss-recent-earnings`: Scripts to
    display historical and recent earnings.

  - Added `contrib/README.md` to provide information about the scripts
    and tools available in the `contrib` directory.
  - Introduced a Poetry project to manage Python dependencies in `contrib`.

- **Testing and Debugging Enhancements**:
  - Added `get_now()` and `mock_get_now()` functions to
    `EarningsTracker` and its tests to support time-based
    functionalities.
  - Implemented `Either::operator<<` and `Jsmn::Object::operator==` to
    facilitate debugging and writing test cases.
  - Factored `parse_json` into a `Jsmn::Object` static method to
    simplify test case generation using literal JSON.

### Changed

- **Build System**:
  - Updated `configure` to use the C++17 standard, fixing compilation
    issues on platforms like Raspiblitz.
  - Improved `commit_hash.h` dependencies and generation to ensure
    correct regeneration when the development tree is modified.

- **Contrib Script Enhancements**:
  - Generalized network parameter handling in `clboss-routing-stats`
    to support multiple networks.
  - Updated `clboss-routing-stats` to utilize an alias cache for
    better performance.

### Fixed

- **Testing**:
  - Increased the timeout for `jsmn/test_performance` tests to prevent
    premature failures during testing.

- **Logging Improvements**:
  - Inserted exception `what()` values into logging messages to
    enhance debugging output and provide more detailed error
    information.

- **Miscellaneous**:
  - Resolved issues with the regeneration of `commit_hash.h` when the
    development tree is altered by Git operations.

### Added

## [0.13.3] - 2024-08-09: "Blinded by the Light"

This point release fixes an important bug by restoring the earned fee
information in CLBOSS.

### Added

- The version string is now logged on startup and in the
  `clboss-status` output ([#205]).
- Added an earnings_tracker diagram.

### Fixed

- The `ForwardFeeMonitor` (and subsequently the `EarningsTracker`) have
  restored ability see fee income ([#222], [#223]).
- A possible vector out of bounds access was removed ([#219]).
- Added totals to clboss-status offchain_earnings_tracker ([#223]).

## [0.13.2] - 2024-07-18: "Bwahaha's Dominion"

### Added

- Added `signet` support ([#148]).
- Updated the seeds list ([#208], 
- Added module diagrams for channel creation, offchain to onchain
  swaps, and channel balancing ([#200], [#203]).

### Changed

- testnet: Reduce the `min_nodes_to_process` because testnet is shrinking ([#209]).
- Improve listpeers handling diagnostics ([#214], [#215]).
- Improve Initialization of OnchainFeeMonitor with Conservative
  Synthetic History ([#210]).

### Fixed

- Converted deprecated listpeer usage to listpeerchannels ([#213], [#198]).
- Recognize `--developer` CLI flag and don't exit giving usage ([#185], [#216])).

## [0.13.1] - 2024-04-16: "E Street Fix"

### Fixed

- CLN `v24.02` deprecated the RPC `msatoshi` fields which needed to be
  converted to `amount_msat` instead.  This caused channel candidates
  to not be found ([#189]) (and maybe other problems).  Fixed in
  ([#190]).
- CLN `v24.02` deprecated the RPC `private` field in the channel info
  RPC data because private channels are no longer present.  Remove
  references to the field because we only want to skip these channels
  anyway.  Fixes ([192])

### Changed

- The minimum number of network nodes seen before initiating certain
  actions is 800 in the bitcoin network.  ([#173]) changes this
  threshold for the testnet (300) and other networks (10).  The new
  thresholds should allow CLBOSS to act when there are fewer available
  nodes.  The bitcoin limit remains 800.

## [0.13] - 2023-09-08: "Born to Run"

### Added

- Continuous Integration (CI) for pull requests!
- Support string "id" fields in the plugin interface.
- Enable SQLITE3 extended error codes.

### Changed

- Disable compiling debug information by default; if you need this,
  explicitly include `-g` in your `configure` command, like so:
  `./configure CXXFLAGS="-O2 -g"`.  This reduces binary size by 20x.
- Avoid parameters/commands deprecated in Core Lightning 0.11.0.

### Fixed

- Can now handle JSON-RPC amounts in either the old convention
  (string, "msat" suffix) or the post 23.05 convention (json number). ([#157], [#164])
- Fixed non-integer blockheights (testnet) ([#170])
- Upgraded libraries and compiler to fix build. ([#169])


## Prior `ChangeLog` entries [formatting change]

- Support string "id" fields in the plugin interface.
- Disable compiling debug information by default; if you need this, explicitly include `-g` in your `configure` command, like so: `./configure CXXFLAGS="-O2 -g"`.  This reduces binary size by 20x.
- Enable SQLITE3 extended error codes.
- Avoid parameters/commands deprecated in Core Lightning 0.11.0.

0.13A
- Disable `InitialRebalancer`, as it is not based on economic rationality.
- You can now disable rebalancing to or from specific peers by using `clboss-unmanage` with the key `balance`.
- Use a single giant `listchannels` call in `FeeModderBySize`.  This should now make CLBOSS usable on nodes with >100 channels.
- Limit the number of concurrent RPC calls we make, to prevent overloading the poor Core Lightning daemon.
- Make `PeerCompetitorFeeMonitor::Surveyor` more efficient by using a new parameter for `listchannels` that was introduced in C-Lightning 0.10.1.  Fall back to the old inefficient algo if the C-Lightning node is < 0.10.1.

0.12 Not Completely Useless
0.11E
- Fix a bug which *removed* `--clboss-min-onchain` instead of adding `--clboss-min-channel` and `--clboss-max-channel`.  LOL.

0.11D
- We now check dowsed channel sizes during preinvestigation and investigation as well, making sure the minimum channel size is respected.
- Add `--clboss-min-channel` and `--clboss-max-channel` settings.
- Make sure `ChannelFinderByPopularity` becomes aggressive at least once, to handle the case where the node was previously (poorly?) managed by a human and might not have good liquidity to the network.
- If our total funds is increased by +25% or more, have `ChannelFinderByPopularity` become more aggressive.
- Support `--clboss-zerobasefee=<require|allow|disallow>`.
- Fix incompatibility with C-Lightning 0.11.x by explicitly using "style": "tlv" instead of "legacy".
- Record offchain-to-onchain swaps, accessible via new `clboss-swaps` command.

0.11C
- Disable `ChannelComplainerByLowSuccessPerDay` for now.
- Adjust our judgment of "low onchain fee" downward (i.e. cheaper) slightly, from 25% +/-5% to 20% +/-3%.
- `ActiveProber` now only does a 2-hop probe always.
- `ChannelComplainerByLowSuccessPerDay` logs a little more on debug prints.
- Tweak parameters for auto-close slightly, being more lenient.
- Fix FreeBSD compile.

0.11B
- `ActiveProber` now also has a background cleaner of its payments.
- `ChannelCreationDecider` now holds off on creating channels if the onchain amount is small relative to all your funds and is small for a "large" channel (~0.16777215 BTC).  This should prevent CLBOSS from making lots of 10mBTC channels when your node is well-funded.
- CLBOSS can now close bad channels.  Enable this ***EXPERIMENTAL*** feature by passing `--clboss-auto-close=true` option to `lightningd`.  If enabled, the `clboss-unmanage` command can disable this for particular peers using the `close` key.
- Remove `libsodium` library, instead use SHA256 implementation from Bitcoin and our own code for basic securtiy issues.
- Add `clboss-unmanage` command to suppress certain aspects of auto-management.
- Fix `InitialRebalancer` bug (introduced in 0.11A) which completely disables it instead of throttling it.

0.11A
- Make `FundsMover` much less willing to pay extra for more private randomized routes.
- New `EarningsRebalancer` is now the primary rebalancer to replace the role of `InitialRebalancer` in previous releases; it will base its rebalancing decisions on earnings of each channel.
- `InitialRebalancer` will now limit how much it will spend on rebalances, as it is intended for the *initial* rebalancing of new channels.
- `FundsMover` is now more parsimonious about its fee budget when it splits moved funding attempts.
- Avoid making multiple channels to nodes with the same IP bin.
- Fix MacOS compile.
- Use `dig -v` to check for `dig` install, instead of `dig localhost`, as the latter may trigger a "real" lookup that will inevitably fail.

0.10 Made of Explodium
0.9A
- Avoid `DELETE ... ORDER BY`, which might not be enabled on the SQLITE3 available on some systems.
- Fix a roundoff error with command `id`s, which would lead to `clboss` eventually crashing after a few days or weeks.

0.8 Facepalm of Doom
0.7D
- Fix latent `printf`-formatting bugs in `SendpayResultMonitor`, which would crash on 32-bit systems.

0.7C
- `FundsMover` now deletes its failing payments immediately instead of letting them languish in your db until the cleanup process gets to them.

0.7B
- Ensure `InitialRebalancer` does not put the destination node at the edge of triggering `InitialRebalancer` again in the next cycle, which was causing multiple rebalances in sequence.
- New option `--clboss-min-onchain=<satoshi>` to indicate how much to leave onchain; defaults to 30000 satoshi, which is suggested to leave onchain in preparation for anchor commitments, but you can leave more (or less) now.
- Document `clboss-status` and `clboss-externpay` commands.
- New commands `clboss-ignore-onchain` and `clboss-notice-onchain` let you temporarily manage onchain funds manually.
- Change onchain fee judgment to use percentile based on the previous 2 weeks of feerates.
- Support MacOS compilation, also checked FreeBSD compilation still works.
- Correct calculation of spendable vs receivable in `NodeBalanceSwapper`.

0.7A
- Properly consider direction of flow when estimating capacities of nodes.
- Properly rebalance channels greater than 42.94mBTC payment limit.
- Use `payment_secret` in rebalances.
- Work around a timing bug in Tor SOCKS5 implementation.
- CLBOSS can now be started and stopped with the `lightningd` `plugin` command.
- Do not use `proxy` if `always-use-proxy` is not `true`.
- New `ChannelFinderByEarnedFee` module proposes peers of our most lucrative peers, to improve alternate routes to popular destinations.

0.6 Nice Job Breaking It, Hero!
0.5E
- Remove busy-wait loop in `FeeModderBySize`.

0.5D
- Tone down `FundsMover` payment cleanup.
- Batch up RPC socket response parsing.

0.5C
- `FundsMover` now has a backup process to clean up its payments.
- `ChannelFinderByListpays` now ignores self-payments instead of possibly proposing self.
- Optimize traversing JSON results for channel finders.
- Reduce processing load when printing really long RPC logs.
- Correctly handle sudden death of `lightningd` process.
- Really, do not delay response to `init`, for reals.

0.5B
- Do not delay response to `init`.

0.5A
- Handle `rpc_command` specially for better RPC response times even when CLBOSS is busy.
- Make compilable on FreeBSD.
- Print more debug logs for internet connection monitoring.
- Limit resources used by rebalancing attempts.
- Long-running processes (channel finders, peer fee competitor measuring) now print progress reports.
- Lowered execution priority of RPC socket reading and parsing, hopefully this will make us more responsive to our hooks.

0.4 Failed a Spot Check
0.3B
- `ChannelFinderByPopularity` now reduces its participation instead of not participating if we have many channels already.
- Channel finders now ensure they only run once even if multiple triggers occur while they are running.

0.3A
- Fixed missing initializations and some checks.
- Fixed build errors in Debian.

0.2 TV Tropes Will Ruin Your Life

0.1A Initial Alpha Release

Local Variables:
mode: markdown
End:
