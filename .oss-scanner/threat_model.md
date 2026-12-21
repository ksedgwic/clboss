# Threat model

CLBOSS is a plugin for Core Lightning that manages a node without an
operator: it opens and closes channels, sets channel fees, asks for
rebalances, and swaps Lightning funds for on-chain funds through a swap
service.  It holds no keys.  It acts by sending commands to
`lightningd`, and `lightningd` carries them out with the node's funds.

The security goal is that nobody other than the operator can use CLBOSS
to lose, lock up or misdirect the node's funds, or to stop it from
working, beyond what the configured limits allow.

## What this project does and where untrusted input enters

CLBOSS runs as a child process of `lightningd`.  It reads plugin
messages on standard input, and it sends commands over the node's RPC
socket (`Boss/Mod/Rpc.cpp`, `Boss/Mod/CommandReceiver.cpp`).  Among the
commands it sends are `multifundchannel`, `close`, `setchannel`, `xpay`,
`sendpay`, `newaddr`, `fundpsbt`, `sendrawtransaction`, `connect` and
`disconnect`.  A party that controls the CLBOSS process controls those
commands.  Memory corruption that remote input can reach is therefore as
serious as a logic bug that moves funds.

Untrusted input:

- Answers of a swap service.  CLBOSS makes reverse swaps with services
  that run the Boltz API v2, the built-in ones or the ones the operator
  lists with `clboss-swap-providers`: it pays the service's hold invoice
  over Lightning and claims the service's on-chain lockup with the
  preimage.  Every field of every answer is untrusted: the pairs and
  fees, the invoice, the lockup address, the swap tree and its scripts,
  the refund key, the timeout height, the lockup transaction, and the
  service's nonce and partial signature for the cooperative claim.  The
  code is in `Boltz/` (`Boltz/Detail/SwapSetupHandler.cpp`,
  `Boltz/Detail/ClaimTxHandler.cpp`, `Boltz/Detail/ServiceImpl.cpp`,
  `Boltz/Detail/swaptree.cpp`, `Boltz/Detail/reverse_terms.cpp`,
  `Boltz/Detail/find_lockup_outnum.cpp`,
  `Boltz/Detail/initial_claim_tx.cpp`), `Secp256k1/Musig.cpp`,
  `Boss/Mod/SwapManager.cpp`, `Boss/Mod/InvoicePayer.cpp` and
  `Boss/Mod/BoltzSwapper/`.  Treat the swap service as the attacker.
- The HTTP connection to the swap service
  (`Boltz/Detail/NormalConnection.cpp`, libcurl).  It uses the system's
  certificate store, and a SOCKS5 proxy when the node has one
  configured.  Some built-in endpoints are onion addresses over plain
  HTTP.  A party on the path, or one with a certificate the system
  trusts, can send any answer.  The checks in the swap code have to hold
  against that party too.
- JSON from those answers and from `lightningd`, parsed in `Jsmn/` (a
  wrapper around `external/jsmn`).  `lightningd` is trusted, but it
  passes on strings that other parties chose: node aliases, addresses,
  invoice descriptions, error messages from peers.
- What peers and the gossip network deliver through `lightningd`:
  `listnodes`, `listchannels`, `listpeerchannels`, forward and payment
  notifications, fee rates of other nodes.  A peer, or any node that
  sends gossip, chooses these values.  Many modules under `Boss/Mod/`
  decide from them.
- DNS answers.  `DnsSeed/get.cpp` runs `dig` (through `torify` when a
  proxy is configured) with `Ev/runcmd.cpp`, which calls `execvp`
  without a shell.  The seed names and the resolvers are fixed in the
  code (`Boss/Mod/ConnectFinderByDns.cpp`).  The output is parsed in
  `DnsSeed/Detail/parse_dig_srv.cpp` and
  `DnsSeed/Detail/decode_bech32_node.cpp`, and each record becomes a
  `nodeid@host:port` string that is given to `connect`.
- Bitcoin transactions that CLBOSS parses itself (`Bitcoin/`), where the
  bytes come from the swap service.  Blocks fetched through `lightningd`
  (`getrawblockbyheight`) come from the operator's own bitcoin backend
  and are trusted.
- Connection attempts to other nodes for the check that the node is
  online (`Net/`, `Boss/Mod/InternetConnectionMonitor.cpp`).

Trusted: the operator, `lightningd` and its bitcoin backend, the other
plugins the operator installed (the `xrebalance` plugin among them), the
options and commands the operator gives, the files in the node's
directory including the database `data.clboss`, and the local Tor proxy.

## Components that matter most

In this order:

1. The swap path.  `Boss/Mod/SwapManager.cpp` (the state of each swap,
   stored in the database), `Boss/Mod/InvoicePayer.cpp` (pays only the
   invoice whose payment hash and amount the swap asked for),
   `Boltz/Detail/SwapSetupHandler.cpp` (checks the service's terms,
   lockup address and swap tree before anything is paid),
   `Boltz/Detail/ClaimTxHandler.cpp` (waits for the lockup to confirm in
   blocks the node has seen, records the claim before the preimage
   leaves, claims with the service's signature or through the claim
   leaf, replaces the claim when fees rise).  The rule: the preimage
   leaves the node only when the lockup pays the amount agreed to an
   output CLBOSS can spend, and the invoice is paid only for a swap
   CLBOSS started.  The service takes no more than
   `clboss-swap-max-provider-fee-ppm` allows; the limit is checked on
   the quotation (`Boss/Mod/SwapManager.cpp`) and again on the swap the
   service creates (`Boltz/Detail/SwapSetupHandler.cpp`).
2. `Secp256k1/` and `Bitcoin/`: MuSig2 signing for the cooperative
   claim, taproot script-path signing, transaction and script encoding.
   A nonce reused, or a signature made over data the service chose, is
   in scope.
3. Parsers of untrusted bytes: `Jsmn/`, `DnsSeed/Detail/`, `Bitcoin/`
   transaction parsing, `Ln/` (amounts, node identifiers, short channel
   identifiers), `Util/` string helpers.
4. `DnsSeed/` and `Ev/runcmd.cpp`: what a DNS answer can put into the
   string given to `connect`, and how the child process and its output
   are handled.
5. The modules that spend or commit funds on their own decision: channel
   opens (`Boss/Mod/ChannelCreator/`,
   `Boss/Mod/ChannelCreationDecider.cpp`,
   `Boss/Mod/OnchainFundsAnnouncer.cpp`), closes
   (`Boss/Mod/PeerComplaintsDesk/`,
   `Boss/Mod/ChannelCreateDestroyMonitor.cpp`), fee setting
   (`Boss/Mod/ChannelFeeSetter.cpp`, `Boss/Mod/FeeModderBy*.cpp`), swap
   requests (`Boss/ModG/Swapper.cpp`,
   `Boss/Mod/NeedsOnchainFundsSwapper.cpp`,
   `Boss/Mod/NodeBalanceSwapper.cpp`) and rebalance requests
   (`Boss/Mod/XRebalancer.cpp`).
6. The database layer (`Sqlite3/`) and the tables each module keeps.  A
   value from a remote party that ends up in SQL text rather than in a
   bound parameter is in scope.

## How to exercise it

The image is a checkout at `/src`, configured with the defaults and
built in the tree with `-Og -g`.  The test programs are built.
`valgrind`, `gdb` and `clang` are installed.

```bash
make -j"$(nproc)" check-TESTS
```

That is the suite to extend.  `configure` found `valgrind`, so every
test runs under it.  One test:

```bash
make check-TESTS TESTS=tests/boss/test_swapmanager
cat tests/boss/test_swapmanager.log
```

Tests are single programs under `tests/`, one per file, listed in
`TESTS` in `Makefile.am`.  Swap tests are in `tests/boltz/`,
`tests/boss/test_swapmanager.cpp` and
`tests/boss/test_invoicepayer_decodepay.cpp`; parser tests in
`tests/jsmn/`, `tests/dnsseed/`, `tests/bitcoin/`, `tests/ln/`.  Module
tests drive a module through the message bus (`S::Bus`) with mock
messages; follow an existing test of the same module.

The code is C++20 with its own asynchronous I/O type (`Ev::Io`) on
libev.  The build uses `-Wall -Werror`.  A build with clang, in a clean
copy of the tree, is `autoreconf -fi` and then
`./configure CC=clang CXX=clang++`.

There is no `lightningd`, no bitcoin backend and no swap service in the
image.  Reproduce a finding as a unit test that feeds the bytes or the
messages to the code, not as a run against a live node.

`dev-boltz`, `dev-boltz-api`, `dev-proxy-connect` and
`dev-boltz-fault-proxy` are developer tools.  The first three are built
and the last is a script.  They are useful to read for how the swap code
is called, but they are not part of the plugin.

## How you rate severity

Name the attacker: the swap service, a party on the path to it, a
Lightning peer, a node that sends gossip, or a party that answers DNS.
A finding that needs the operator's RPC access, the operator's files or
a setting the documentation advises against is Low, whatever its effect.

`clboss-auto-close` is not such a setting.  It is off by default, and
many operators switch it on.  Rate a finding that needs it on by the
lists below.

### Critical

- Funds lost to a remote party: an invoice paid that CLBOSS did not ask
  for, or for more than the swap's amount; a preimage that leaves the
  node while the lockup is missing, unconfirmed, too small, or not
  spendable by CLBOSS; a claim that pays an address the remote party
  chose; a signature the remote party can use to take the lockup back
  after the invoice is paid.
- Memory corruption or command injection that a remote party can reach,
  in the plugin process.

### High

- A remote party makes CLBOSS open or close channels, or start swaps,
  beyond the limits the operator configured (`clboss-min-onchain`,
  `clboss-min-channel`, `clboss-max-channel`, `clboss-auto-close`,
  `clboss-unmanage`, `clboss-swap-max-provider-fee-ppm`), at a cost to
  the node.
- With `clboss-auto-close` on, a remote party makes CLBOSS close a
  channel with a single cheap message.
- A remote party makes CLBOSS lose the record of a swap in flight, so
  that a lockup is never claimed.
- A remote party can crash the plugin at every start, or corrupt the
  database so that it does not start.

### Medium

- A remote party can crash or hang the plugin once, and a restart
  recovers.
- A remote party can stop one function for the life of the process
  without a loss of funds, for example no further swaps or no further
  channel opens.
- Funds locked until a swap's timeout more often than the service's own
  refusal to cooperate would cause.

### Low

- Anything that needs a developer tool, a developer environment variable
  (`BOLTZ_API_BASE`, `BOLTZ_PROXY`, `BOLTZ_SCRIPT_PATH_ONLY`),
  `--debugger`, or a build option that is off by default.
- Wrong or noisy log lines, wrong figures in a status command.
- Bugs in `contrib/` scripts.

A bug with no path to lost or locked funds, to an action against a
configured limit, or to a crash, a hang or a stopped function caused by
a remote party is not a vulnerability.  Do not report it here; it is
welcome as an ordinary issue.

## Known gaps to leave alone

Do not report these again unless you show a new path that makes them
worse:

- CLBOSS decides from what peers and gossip tell it.  A peer can
  influence the fees CLBOSS sets, the nodes it opens channels to and the
  channels it closes, by behaving in a certain way.  That is the design.
  Only a decision that goes beyond a configured limit, or that a single
  cheap message can force, is a finding.
- A swap service can take the payment's hold and then not lock up, or
  not sign the cooperative claim.  The swap then ends at its timeout and
  the payment fails back to the node, or CLBOSS claims through the claim
  leaf.  The cost is funds held until the timeout.
- A swap payment that finds no route is tried again only after a day
  (issue #419).
- The `listpays` calls without a filter are slow and use much memory on
  a node with a long payment history (issue #404).
- CLBOSS trusts the system's certificate store and does not pin the
  certificate of a swap service.
- A swap service that does not answer, or that refuses a swap, is not a
  finding.

Bugs that live entirely inside `external/secp256k1`, `external/jsmn`,
libcurl, libev or sqlite belong in those projects.  Report one here only
when CLBOSS's use of the library makes it reachable, and say where the
fix belongs.

## Out of scope for this image

`contrib/` (operator scripts), `reproducible/`, `docs/`, `flake.nix` and
the other Nix files, and the developer tools named above.

## Reports

- One root cause per report.
- A reproducer that runs offline in this image: a test program under
  `tests/`, with the input bytes or messages and what you observed (the
  valgrind output, the assertion, or the command CLBOSS sent that it
  should not have sent).
- A minimal patch against the checked-out tree in the style of the
  surrounding code (tabs, the existing comment style), without unrelated
  refactoring, with a regression test added to `TESTS` in `Makefile.am`.
- Say which attacker the finding needs and which configuration you used.
