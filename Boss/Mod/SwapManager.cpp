#include"Boltz/claim_blocks_past_timeout.hpp"
#include"Boss/Mod/SwapManager.hpp"
#include"Boss/Msg/AcceptSwapQuotation.hpp"
#include"Boss/Msg/Block.hpp"
#include"Boss/Msg/DbResource.hpp"
#include"Boss/Msg/ListfundsResult.hpp"
#include"Boss/Msg/ManifestOption.hpp"
#include"Boss/Msg/Manifestation.hpp"
#include"Boss/Msg/Option.hpp"
#include"Boss/Msg/PayInvoice.hpp"
#include"Boss/Msg/ProvideStatus.hpp"
#include"Boss/Msg/ProvideSwapQuotation.hpp"
#include"Boss/Msg/RequestListpays.hpp"
#include"Boss/Msg/RequestNewaddr.hpp"
#include"Boss/Msg/ResponseListpays.hpp"
#include"Boss/Msg/ResponseNewaddr.hpp"
#include"Boss/Msg/SolicitStatus.hpp"
#include"Boss/Msg/SolicitSwapQuotation.hpp"
#include"Boss/Msg/SwapCompleted.hpp"
#include"Boss/Msg/SwapPreimageRevealed.hpp"
#include"Boss/Msg/SwapCreation.hpp"
#include"Boss/Msg/SwapRequest.hpp"
#include"Boss/Msg/SwapResponse.hpp"
#include"Boss/Msg/Timer10Minutes.hpp"
#include"Boss/concurrent.hpp"
#include"Boss/log.hpp"
#include"Boss/random_engine.hpp"
#include"Ev/Io.hpp"
#include"Ev/foreach.hpp"
#include"Ev/now.hpp"
#include"Ev/yield.hpp"
#include"S/Bus.hpp"
#include"Sqlite3.hpp"
#include"Util/make_unique.hpp"
#include"Uuid.hpp"
#include<algorithm>
#include<assert.h>
#include<cctype>
#include<inttypes.h>
#include<queue>
#include<random>
#include<sstream>
#include<stdexcept>

namespace {

/* The default of `clboss-swap-max-provider-fee-ppm`, 2%.  Swap
 * services take 0.5% to 1% and their mining fees, so a swap of
 * ordinary size stays below this unless onchain fees are high.  */
auto const default_max_fee_ppm = std::int64_t(20000);

}

namespace Boss { namespace Mod {

class SwapManager::Impl {
private:
	S::Bus& bus;
	Sqlite3::Db db;
	bool getting_address;
	double getting_address_start;
	bool getting_invoice;
	double getting_invoice_start;
	/* Stalled-loop watchdog window; see check_stall.  Settable
	 * for tests.  */
	double stall_timeout_secs;
	/* The round of each loop: the number of the item it is
	 * on, counting a restart by check_stall as a new item.
	 * Every request a loop sends carries its round, and the
	 * answer carries it back; an answer from another round
	 * belongs to a request the loop has given up on (#383).  */
	std::uint64_t address_round;
	std::uint64_t invoice_round;

public:
	Impl() =delete;
	Impl(Impl&&) =delete;
	Impl(Impl const&) =delete;

	explicit
	Impl( S::Bus& bus_
	    ) : bus(bus_)
	      , getting_address(false)
	      , getting_address_start(0.0)
	      , getting_invoice(false)
	      , getting_invoice_start(0.0)
	      , stall_timeout_secs(1800.0)
	      , address_round(0)
	      , invoice_round(0)
	      { start(); }

	void set_stall_timeout_secs(double secs) {
		stall_timeout_secs = secs;
	}

private:
	/* /!\ db column 'state', do not change numbers!  */
	enum State
	{ NeedsOnchainAddress = 0
	, NeedsInvoice = 1
	, AwaitingResult = 2
	};

	void start() {
		bus.subscribe<Msg::Manifestation
			     >([this](Msg::Manifestation const& _) {
			return bus.raise(Msg::ManifestOption{
				"clboss-swap-selection", Msg::OptionType_String,
				Json::Out::direct(std::string("weighted")),
				"How to choose among swap services that "
				"quote for a swap: `best-rate` takes the "
				"lowest fee, `random` takes any with equal "
				"chance, `weighted` (the default) is random "
				"but favors lower fees.  Dynamic: settable "
				"at runtime via `lightning-cli setconfig`.",
				/* dynamic = */ true
			});
		});
		bus.subscribe<Msg::Manifestation
			     >([this](Msg::Manifestation const& _) {
			return bus.raise(Msg::ManifestOption{
				"clboss-swap-max-provider-fee-ppm",
				Msg::OptionType_Int,
				Json::Out::direct(default_max_fee_ppm),
				"The most a swap service may take for a swap, "
				"in parts per million of the amount sent, its "
				"percentage and its mining fees together; a "
				"quotation above it is not taken.  The "
				"default is 20000, 2%.  Negative is no "
				"limit.  Dynamic: settable at runtime via "
				"`lightning-cli setconfig`.",
				/* dynamic = */ true
			});
		});
		bus.subscribe<Msg::Option
			     >([this](Msg::Option const& o) {
			if (o.name != "clboss-swap-max-provider-fee-ppm")
				return Ev::lift();
			/* A number at startup, a string via setconfig.  */
			auto v = std::int64_t(0);
			try {
				if (o.value.is_number())
					v = std::int64_t(double(o.value));
				else if (o.value.is_string()) {
					/* std::stoll stops at the first
					 * non-digit without complaint.  */
					auto s = std::string(o.value);
					auto pos = std::size_t(0);
					v = std::stoll(s, &pos);
					while ( pos < s.size()
					     && std::isspace((unsigned char) s[pos])
					      )
						++pos;
					if (pos != s.size())
						throw std::invalid_argument(
							"trailing text"
						);
				} else
					throw std::invalid_argument(
						"unsupported value type"
					);
			} catch (std::exception const&) {
				o.reject( "clboss-swap-max-provider-fee-ppm: "
					  "not a valid number"
					);
				return Boss::log( bus, Warn
						, "SwapManager: "
						  "clboss-swap-max-provider-fee-ppm: "
						  "not a valid number; keeping "
						  "the current setting."
						);
			}
			max_fee_ppm = v;
			if (v < 0)
				return Boss::log( bus, Info
						, "SwapManager: no limit on "
						  "the fee of a swap."
						);
			return Boss::log( bus, Info
					, "SwapManager: a swap may cost at "
					  "most %" PRIi64 " ppm."
					, v
					);
		});
		bus.subscribe<Msg::Option
			     >([this](Msg::Option const& o) {
			if (o.name != "clboss-swap-selection")
				return Ev::lift();
			auto svalue = o.value.is_string() ? std::string(o.value)
							  : std::string();
			if (svalue == "best-rate")
				selection = Selection_BestRate;
			else if (svalue == "random")
				selection = Selection_Random;
			else if (svalue == "weighted")
				selection = Selection_Weighted;
			else {
				auto msg = std::string(
					"clboss-swap-selection must be "
					"best-rate, random, or weighted"
				);
				if (o.reject_reason)
					*o.reject_reason = msg;
				return Boss::log( bus, Warn
						, "SwapManager: %s; got '%s', "
						  "keeping the current setting."
						, msg.c_str()
						, svalue.c_str()
						);
			}
			return Boss::log( bus, Info
					, "SwapManager: swap service "
					  "selection: %s."
					, svalue.c_str()
					);
		});
		bus.subscribe<Msg::DbResource
			     >([this](Msg::DbResource const& r) {
			db = r.db;
			return on_init();
		});
		bus.subscribe<Msg::Timer10Minutes
			     >([this](Msg::Timer10Minutes const& _) {
			return Boss::concurrent(on_periodic());
		});
		bus.subscribe<Msg::ResponseNewaddr
			     >([this](Msg::ResponseNewaddr const& r) {
			if (r.requester != this)
				return Ev::lift();
			if (r.round != address_round)
				return drop_late("newaddr", r.round
						, address_round
						);
			return Boss::concurrent(
				on_response_newaddr(r.address)
			);
		});
		bus.subscribe<Msg::ProvideSwapQuotation
			     >([this](Msg::ProvideSwapQuotation const& q) {
			if (q.solicitor != this)
				return Ev::lift();
			if (q.round != invoice_round)
				return drop_late("swap-quotation", q.round
						, invoice_round
						);
			/* Not concurrent since the processing expects
			 * synchronous response.  */
			return on_provide_swap_quotation( q.fee, q.provider
							, q.provider_name
							);
		});
		bus.subscribe<Msg::SwapCreation
			     >([this](Msg::SwapCreation const& s) {
			if (s.solicitor != this)
				return Ev::lift();
			if (s.round != invoice_round)
				return drop_late("swap-creation", s.round
						, invoice_round
						);
			return Boss::concurrent(
				on_swap_creation(s)
			);
		});
		bus.subscribe<Msg::SwapPreimageRevealed
			     >([this](Msg::SwapPreimageRevealed const& r) {
			/* Synchronous: the provider commits the
			 * transaction right after this.  */
			on_preimage_revealed(*r.dbtx, r.payment_hash);
			return Ev::lift();
		});
		bus.subscribe<Msg::ResponseListpays
			     >([this](Msg::ResponseListpays const& r) {
			return Boss::concurrent(
				on_response_listpays(r)
			);
		});
		bus.subscribe<Msg::ListfundsResult
			     >([this](Msg::ListfundsResult const& r) {
			return Boss::concurrent(
				on_listfunds_result(r)
			);
		});
		bus.subscribe<Msg::SwapRequest
			     >([this](Msg::SwapRequest const& r) {
			/* Not concurrent since we need the db transaction.  */
			return on_swap_request(r);
		});
		bus.subscribe<Msg::Block
			     >([this](Msg::Block const& b) {
			return Boss::concurrent(
				on_block(b.height)
			);
		});
		bus.subscribe<Msg::SolicitStatus
			     >([this](Msg::SolicitStatus const&) {
			/* Not concurrent, this has to reply
			 * synchronously.  */
			return on_solicit_status();
		});
	}

	/* An answer to a request of an earlier round: the loop
	 * gave up waiting for it and asked again, and the answer
	 * to that is the one it waits for.  An unused address or
	 * an unpaid invoice is harmless.  */
	Ev::Io<void> drop_late( char const* what
			      , std::uint64_t round
			      , std::uint64_t current
			      ) {
		return Boss::log( bus, Debug
				, "SwapManager: dropping late %s "
				  "response of round %llu, now in "
				  "round %llu."
				, what
				, (unsigned long long) round
				, (unsigned long long) current
				);
	}

	/* On initialize.  */
	Ev::Io<void> on_init() {
		return db.transact().then([](Sqlite3::Tx tx) {
			tx.query_execute(R"QRY(
			CREATE TABLE IF NOT EXISTS "SwapManager"
			     ( uuid TEXT UNIQUE
			     -- in millisatoshis
			     , amount INTEGER NOT NULL
			     , min_amount INTEGER NOT NULL

			     -- current state.
			     , state INTEGER NOT NULL

			     -- onchain address.
			     , address TEXT

			     -- current being tried
			     , payment_hash TEXT
			     , timeout INTEGER
			     );
			CREATE INDEX IF NOT EXISTS "SwapManager_hash_index"
			    ON "SwapManager"(payment_hash)
			     ;
			CREATE INDEX IF NOT EXISTS "SwapManager_address_index"
			    ON "SwapManager"(address)
			     ;

			-- This is just a list of addresses whose swap has
			-- failed.
			-- When a swap is failed, we delete the swap and
			-- put its address here, and future swaps can
			-- use these instead of generating new addresses.
			CREATE TABLE IF NOT EXISTS "SwapManager_addrcache"
			     ( id INTEGER PRIMARY KEY -- ROWID
			     , address TEXT NOT NULL
			     );

			-- A mapping of swaps and the name of the provider
			-- of the swap service.
			CREATE TABLE IF NOT EXISTS "SwapManager_provider"
			     ( uuid TEXT UNIQUE
			       REFERENCES "SwapManager"(uuid)
			       ON DELETE CASCADE
			       ON UPDATE RESTRICT
			     , name TEXT NOT NULL
			     );

			-- Used to coordinate information on completion
			-- of swaps.
			-- This table is for swaps that have already been
			-- seen onchain.
			CREATE TABLE IF NOT EXISTS "SwapManager_comp_onchain"
			     ( payment_hash TEXT UNIQUE
			     , amount_received INTEGER NOT NULL
			     , provider_name TEXT NOT NULL
			     );
			-- This table is for swaps that have already been
			-- succeeded on-Lightning payment.
			CREATE TABLE IF NOT EXISTS "SwapManager_comp_pay"
			     ( payment_hash TEXT UNIQUE
			     , amount_sent INTEGER NOT NULL
			     );
			-- Swaps whose preimage the provider has.
			-- Written in the provider's transaction at
			-- the reveal.  The provider can settle the
			-- payment from then on, so the swap counts as
			-- paid even while `listpays` still says
			-- pending, or says the payment failed.
			-- failure_logged is 1 once a failed payment
			-- of the swap has been logged at Warn.
			CREATE TABLE IF NOT EXISTS "SwapManager_comp_reveal"
			     ( payment_hash TEXT UNIQUE
			     , failure_logged INTEGER NOT NULL DEFAULT 0
			     );

			-- Sanity check to remove erroneous blank addresses
			-- from the address cache.
			DELETE FROM SwapManager_addrcache
			 WHERE address IS NULL
			  OR address = '';
			)QRY");
			tx.commit();

			return Ev::lift();
		}).then([this]() {
			return Boss::concurrent(on_periodic());
		});
	}

	/* Queue of swaps that need a new address.  */
	std::queue<Uuid> needs_address;
	/* Queue of swaps that need an invoice from a swap provider.  */
	std::queue<Uuid> needs_invoice;

	Ev::Io<void> on_periodic() {
		return check_stall( "address"
				  , getting_address
				  , getting_address_start
				  ).then([this]() {
			return check_stall( "invoice"
					  , getting_invoice
					  , getting_invoice_start
					  );
		}).then([this]() {
			return load_queue( needs_address
					 , NeedsOnchainAddress
					 ).then([this]() {
				return Boss::concurrent(
					process_needs_address()
				);
			});
		}).then([this]() {
			return load_queue( needs_invoice
					 , NeedsInvoice
					 ).then([this]() {
				return Boss::concurrent(
					process_needs_invoice()
				);
			});
		}).then([this]() {
			return initiate_check_payments();
		});
	}
	Ev::Io<void> load_queue(std::queue<Uuid>& q, State s) {
		return db.transact().then([ &q
					  , s
					  ](Sqlite3::Tx tx) {
			if (!q.empty()) {
				/* Abort after all.  */
				tx.rollback();
				return Ev::lift();
			}

			auto res = tx.query(R"QRY(
			SELECT uuid FROM "SwapManager"
			 WHERE state = :state
			     ;
			)QRY")
				.bind(":state", int(s))
				.execute();
			for (auto& r : res) {
				q.push(Uuid(
					r.get<std::string>(0)
				));
			}
			tx.commit();
			return Ev::lift();
		});
	}

	/* The getting_* flags serialize their loops, but a loop's
	 * continuation can arrive via a bus response that may never
	 * come (a newaddr or swap-provider chain dying mid-flight),
	 * leaving the flag set and the loop dead for the process
	 * lifetime -- every later tick would no-op silently.  Clear
	 * a flag stuck longer than stall_timeout_secs so the same
	 * tick restarts the loop and retries the queue front.  */
	Ev::Io<void> check_stall( char const* what
				, bool& flag
				, double& start
				) {
		if (!flag || Ev::now() - start < stall_timeout_secs)
			return Ev::lift();
		flag = false;
		return Boss::log( bus, Warn
				, "SwapManager: %s loop stalled for "
				  "%.0f minutes; restarting it."
				, what
				, (Ev::now() - start) / 60.0
				);
	}

	/* Processing of items in needs-address.  */
	Ev::Io<void> process_needs_address() {
		if (getting_address)
			return Ev::lift();
		getting_address = true;
		return loop_needs_address();
	}
	Ev::Io<void> loop_needs_address() {
		if (needs_address.empty()) {
			getting_address = false;
			return Boss::log( bus, Debug
					, "SwapManager: "
					  "no more swaps need addresses"
					);
		}
		/* The watchdog measures the current item, not the
		 * loop: a queue of several swaps progresses one
		 * round trip at a time and must not read as stalled.  */
		getting_address_start = Ev::now();
		++address_round;
		auto uuid = needs_address.front();
		return Boss::log( bus, Debug
				, "SwapManager: Swap %s getting address."
				, std::string(uuid).c_str()
				).then([this]() {
			return db.transact();
		}).then([this](Sqlite3::Tx tx) {
			auto uuid = needs_address.front();

			/* First, try to get an address from the addrcache.  */
			auto check = tx.query(R"QRY(
			SELECT id, address FROM "SwapManager_addrcache"
                         WHERE address IS NOT NULL
                          AND address <> ''
			 ORDER BY id
			 LIMIT 1
			     ;
			)QRY").execute();
			for (auto& r : check) {
				/* Got one!  Move from address cache to
				 * actual swap.
				 */
				auto id = r.get<std::uint64_t>(0);
				auto address = r.get<std::string>(1);
				tx.query(R"QRY(
				DELETE FROM SwapManager_addrcache
				 WHERE id = :id
				     ;
				)QRY")
					.bind(":id", id)
					.execute();
				return load_address( std::move(tx)
						   , std::move(uuid)
						   , std::move(address)
						   );
			}
			tx.commit();

			return bus.raise(Msg::RequestNewaddr{
				this, address_round
			});
		});
	}
	Ev::Io<void> on_response_newaddr(std::string n_address) {
		/* A response landing after check_stall reset the loop,
		 * and before the loop restarts in a new round, has no
		 * claim on the queue front; drop it -- an unused
		 * address is harmless, and the restarted loop requests
		 * its own.  */
		if (!getting_address || needs_address.empty())
			return Boss::log( bus, Debug
					, "SwapManager: dropping late "
					  "newaddr response."
					);
		auto address = std::make_shared<std::string>(
			std::move(n_address)
		);
		return db.transact().then([this, address](Sqlite3::Tx tx) {
			auto uuid = needs_address.front();
			return load_address( std::move(tx)
					   , std::move(uuid)
					   , std::move(*address)
					   );
		});
	}
	Ev::Io<void> load_address( Sqlite3::Tx tx
				 , Uuid uuid
				 , std::string address
				 ) {
		tx.query(R"QRY(
		UPDATE SwapManager
		   SET address = :address
		     , state = :newstate
		 WHERE uuid = :uuid
		   AND state = :oldstate
		     ;
		)QRY")
			.bind(":address", address)
			.bind(":oldstate"
			     , (int) NeedsOnchainAddress
			     )
			.bind(":newstate", (int) NeedsInvoice)
			.bind(":uuid", std::string(uuid))
			.execute();
		tx.commit();

		/* Pop it off.  */
		needs_address.pop();

		auto act = Boss::log( bus, Debug
				    , "SwapManager: Swap %s got address %s"
				    , std::string(uuid).c_str()
				    , std::string(address).c_str()
				    );
		/* Do we need to start up the invoice-getting loop as well?  */
		if (needs_invoice.empty()) {
			act = std::move(act).then([this]() {
				return Boss::concurrent(
					process_needs_invoice()
				);
			});
		}
		/* Push it in the needs-invoice loop.  */
		needs_invoice.push(std::move(uuid));

		return std::move(act).then([]() {
			return Ev::yield();
		}).then([this]() {
			return loop_needs_address();
		});
	}

	/* Processing of items in needs-invoice.  */
	Ev::Io<void> process_needs_invoice() {
		if (getting_invoice)
			return Ev::lift();
		getting_invoice = true;
		return loop_needs_invoice();
	}

	struct Quotation {
		std::uint64_t score;
		void* provider;
		std::string provider_name;
		Quotation( std::uint64_t score_
			 , void* provider_
			 , std::string provider_name_
			 ) : score(score_)
			   , provider(provider_)
			   , provider_name(std::move(provider_name_))
			   { }
	};

	enum Selection
	{ Selection_Weighted
	, Selection_Random
	, Selection_BestRate
	};
	Selection selection = Selection_Weighted;
	/* `clboss-swap-max-provider-fee-ppm`; negative is no limit.  */
	std::int64_t max_fee_ppm = default_max_fee_ppm;

	std::vector<Quotation> quotations;
	Ln::Amount amount;
	std::string address;

	Ev::Io<void> loop_needs_invoice() {
		if (needs_invoice.empty()) {
			getting_invoice = false;
			return Ev::lift();
		}
		/* Per item, as in loop_needs_address.  */
		getting_invoice_start = Ev::now();
		auto round = ++invoice_round;
		quotations.clear();
		return db.transact().then([this, round](Sqlite3::Tx tx) {
			/* Get the amount of the swap.  */
			auto uuid = needs_invoice.front();
			auto fetch = tx.query(R"QRY(
			SELECT amount, address FROM "SwapManager"
			 WHERE uuid = :uuid
			     ;
			)QRY")
				.bind(":uuid", std::string(uuid))
				.execute()
				;
			for (auto& r : fetch) {
				amount = Ln::Amount::msat(
					r.get<std::uint64_t>(0)
				);
				address = r.get<std::string>(1);
			}
			tx.commit();

			return bus.raise(Msg::SolicitSwapQuotation{
				amount, this, round
			});
		}).then([this, round]() {
			/* Stale: checked again below.  */
			if (round != invoice_round)
				return Ev::lift();
			auto uuid = needs_invoice.front();
			return Boss::log( bus, Debug
					, "SwapManager: Swap %s got %zu "
					  "quotes for amount %s."
					, std::string(uuid).c_str()
					, quotations.size()
					, std::string(amount).c_str()
					);
		}).then([this, round]() {
			/* The quotations came back after check_stall
			 * restarted the loop: the quotations and the
			 * queue front are the new round's, and it
			 * accepts a quotation of its own.  */
			if (round != invoice_round)
				return drop_late("swap-quotation", round
						, invoice_round
						);
			/* The last quotation is tried first.
			 * Shuffle, so that equal scores below do not
			 * always favor whichever quoted first.  */
			std::shuffle( quotations.begin(), quotations.end()
				    , Boss::random_engine
				    );
			/* best-rate keeps the fee as the score; random
			 * keeps the shuffle; weighted draws a score up
			 * to the fee.  */
			if (selection == Selection_Random)
				return loop_quotations();
			if (selection == Selection_Weighted) {
				for (auto& q : quotations) {
					auto dist = std::uniform_int_distribution<std::uint64_t>(
						0, q.score
					);
					q.score = dist(Boss::random_engine);
				}
			}

			/* Sort quotations, from highest-fee to lowest-fee.  */
			std::stable_sort( quotations.begin(), quotations.end()
					, []( Quotation const& a
					    , Quotation const& b
					    ) {
				return a.score > b.score;
			});

			/* Enter the quotations loop.  */
			return loop_quotations();
		});
	}
	Ev::Io<void> on_provide_swap_quotation( Ln::Amount fee
					      , void* provider
					      , std::string provider_name
					      ) {
		/* fee / amount > limit / 1000000, without dividing.  */
		if ( max_fee_ppm >= 0
		  && double(fee.to_msat()) * 1000000.0
		   > double(amount.to_msat()) * double(max_fee_ppm)
		   ) {
			return Boss::log( bus, Warn
					, "SwapManager: %s asks %s to swap "
					  "%s, above the %" PRIi64 " ppm of "
					  "clboss-swap-max-provider-fee-ppm; "
					  "not taken."
					, provider_name.c_str()
					, std::string(fee).c_str()
					, std::string(amount).c_str()
					, max_fee_ppm
					);
		}
		quotations.emplace_back( fee.to_msat()
				       , provider
				       , std::move(provider_name)
				       );
		return Ev::lift();
	}
	/* Process the quotations.  */
	Ev::Io<void> loop_quotations() {
		if (quotations.size() == 0) {
			auto uuid = std::move(needs_invoice.front());
			/* Fail the current swap.  */
			needs_invoice.pop();
			return Ev::yield().then([this, uuid]() {
				return shrink_or_abandon(uuid);
			}).then([this]() {
				/* Go to next swap.  */
				return loop_needs_invoice();
			});
		}

		auto const& quotation = quotations[quotations.size() - 1];
		return bus.raise(Msg::AcceptSwapQuotation{
			amount, address,
			this, quotation.provider,
			invoice_round,
			max_fee_ppm
		});
	}
	/* On swap creation.  */
	Ev::Io<void> on_swap_creation(Msg::SwapCreation const& s) {
		/* Same staleness rule as newaddr responses: with no
		 * live invoice loop, this response is from a round
		 * check_stall already abandoned, and the loop has not
		 * restarted in a new one yet.  */
		if (!getting_invoice || needs_invoice.empty())
			return Boss::log( bus, Debug
					, "SwapManager: dropping late "
					  "swap-creation response."
					);
		if (!s.success) {
			/* Remove a quotation and try again.  */
			quotations.pop_back();
			return Ev::yield().then([this]() {
				return loop_quotations();
			});
		}

		auto const& quotation = quotations[quotations.size() - 1];
		auto const& provider_name = quotation.provider_name;

		auto swap = std::make_shared<Msg::SwapCreation>(s);

		/* Otherwise, set up the swap.  */
		return db.transact().then([ this
					  , swap
					  , provider_name
					  ](Sqlite3::Tx tx) {
			auto uuid = needs_invoice.front();

			tx.query(R"QRY(
			UPDATE "SwapManager"
			   SET state = :state
			     , payment_hash = :payment_hash
			     , timeout = :timeout
			 WHERE uuid = :uuid
			     ;
			)QRY")
				.bind(":state", (int)AwaitingResult)
				.bind(":payment_hash"
				     , std::string(swap->hash)
				     )
				.bind(":timeout"
				     , swap->timeout_blockheight
				     )
				.bind(":uuid", std::string(uuid))
				.execute();
			tx.query(R"QRY(
			INSERT OR REPLACE INTO "SwapManager_provider"
			     VALUES( :uuid
				   , :provider
				   );
			)QRY")
				.bind(":uuid", std::string(uuid))
				.bind(":provider", provider_name)
				.execute();
			tx.commit();
			/* Now send the PayInvoice message.  The
			 * provider was asked for an invoice on the
			 * hash of our preimage, for the swap amount
			 * in whole satoshis; InvoicePayer pays only
			 * an invoice that decodes to those (#329).
			 */
			return bus.raise(Msg::PayInvoice{
				swap->invoice,
				swap->hash,
				Ln::Amount::sat(amount.to_sat())
			});
		}).then([this, swap]() {
			auto uuid = needs_invoice.front();
			return Boss::log( bus, Debug
					, "SwapManager: Swap %s got "
					  "invoice %s hash %s "
					  "timeout %u"
					, std::string(uuid).c_str()
					, swap->invoice.c_str()
					, std::string(swap->hash).c_str()
					, (unsigned int)
					  swap->timeout_blockheight
					);
		}).then([]() {
			return Ev::yield();
		}).then([this]() {
			needs_invoice.pop();
			return loop_needs_invoice();
		});
	}

	/* The swap's attempt failed.  Try again with a smaller
	 * amount, back in the needs-invoice loop, or abandon the
	 * swap when it is at its minimum already.  */
	Ev::Io<void> shrink_or_abandon(Uuid uuid) {
		return db.transact().then([this, uuid](Sqlite3::Tx tx) {
			auto fetch = tx.query(R"QRY(
			SELECT amount, min_amount
			  FROM "SwapManager"
			 WHERE uuid = :uuid
			     ;
			)QRY")
				.bind(":uuid", std::string(uuid))
				.execute();
			auto amount = std::uint64_t();
			auto min_amount = std::uint64_t();
			for (auto& r : fetch) {
				amount = r.get<std::uint64_t>(0);
				min_amount = r.get<std::uint64_t>(1);
			}

			/* cannot go lower!  */
			if (amount == min_amount)
				return abandon_swap(std::move(tx), uuid);

			/* Reduce.  */
			auto dist = std::uniform_int_distribution<std::uint64_t>(
				amount / 4, amount * 3 / 4
			);
			amount = dist(Boss::random_engine);
			if (amount < min_amount)
				amount = min_amount;
			tx.query(R"QRY(
			UPDATE "SwapManager"
			   SET state = :state
			     , amount = :amount
			     , payment_hash = NULL
			     , timeout = NULL
			 WHERE uuid = :uuid
			     ;
			)QRY")
				.bind(":state", (int)NeedsInvoice)
				.bind(":amount", amount)
				.bind(":uuid", std::string(uuid))
				.execute();
			tx.commit();
			/* Push it back to the needs-invoice queue.  */
			needs_invoice.push(uuid);
			/* Log, then restart needs-invoice if needed.  */
			return Boss::log( bus, Debug
					, "SwapManager: Swap %s reduced to "
					  "%zu msat."
					, std::string(uuid).c_str()
					, std::size_t(amount)
					).then([this]() {
				return Boss::concurrent(
					process_needs_invoice()
				);
			});
		});
	}

	/* Gives up on the swap: its address goes back to the pool
	 * and its row goes.  */
	Ev::Io<void> abandon_swap(Sqlite3::Tx tx, Uuid uuid) {
		/* Move the address to the addrcache.  */
		auto fetch = tx.query(R"QRY(
		SELECT address
		  FROM "SwapManager"
		 WHERE uuid = :uuid
		     ;
		)QRY")
			.bind(":uuid", std::string(uuid))
			.execute();
		auto address = std::string();
		for (auto& r : fetch)
			address = r.get<std::string>(0);
		if (!address.empty()) {
			tx.query(R"QRY(
		        INSERT INTO "SwapManager_addrcache"
		        VALUES(NULL, :address);
		        )QRY")
				.bind(":address", address)
				.execute();
		}

		return finish_abandon(std::move(tx), uuid);
	}

	/* Gives up on a swap whose payment went through.  Its
	 * address stays out of the pool: a claim broadcast before
	 * the give-up can still confirm, and funds arriving at a
	 * recycled address would be credited to whichever swap got
	 * it next.  Its payment record goes with it; nothing is
	 * left to match it to.  */
	Ev::Io<void> abandon_paid_swap(Sqlite3::Tx tx, Uuid uuid) {
		tx.query(R"QRY(
		DELETE FROM "SwapManager_comp_pay"
		 WHERE payment_hash = ( SELECT payment_hash
					  FROM "SwapManager"
					 WHERE uuid = :uuid
				      )
		     ;
		)QRY")
			.bind(":uuid", std::string(uuid))
			.execute();
		tx.query(R"QRY(
		DELETE FROM "SwapManager_comp_reveal"
		 WHERE payment_hash = ( SELECT payment_hash
					  FROM "SwapManager"
					 WHERE uuid = :uuid
				      )
		     ;
		)QRY")
			.bind(":uuid", std::string(uuid))
			.execute();

		return finish_abandon(std::move(tx), uuid);
	}

	/* The tail of both: the row goes and the requester hears
	 * of the failure.  */
	Ev::Io<void> finish_abandon(Sqlite3::Tx tx, Uuid uuid) {
		/* Delete the swap itself.  */
		tx.query(R"QRY(
		DELETE FROM "SwapManager"
		 WHERE uuid = :uuid
		     ;
		)QRY")
			.bind(":uuid", std::string(uuid))
			.execute();

		/* Move the db tx to a shared pointer.  */
		auto sh_tx = std::make_shared<Sqlite3::Tx>(std::move(tx));
		/* Inform the failure.  */
		return Boss::log( bus, Info
				, "SwapManager: Swap %s failed."
				, std::string(uuid).c_str()
				).then([this, sh_tx, uuid]() {
			return bus.raise(Msg::SwapResponse{
				sh_tx, uuid, false, Ln::Amount()
			});
		}).then([sh_tx]() {
			if (*sh_tx)
				sh_tx->commit();
			return Ev::lift();
		});
	}

	/* Raise RequestListpays on all AwaitingResult
	 * swaps.  */
	Ev::Io<void> initiate_check_payments() {
		return db.transact().then([this](Sqlite3::Tx tx) {
			auto fetch = tx.query(R"QRY(
			SELECT payment_hash
			  FROM "SwapManager"
			 WHERE state = :state
			     ;
			)QRY")
				.bind(":state", (int)AwaitingResult)
				.execute();
			auto hashes = std::vector<Sha256::Hash>();
			for (auto& r : fetch)
				hashes.push_back(Sha256::Hash(
					r.get<std::string>(0)
				));

			tx.commit();

			auto f = [this](Sha256::Hash h) {
				return bus.raise(Msg::RequestListpays{h});
			};

			return Ev::foreach(f, std::move(hashes));
		});
	}
	/* Check response to RequestListpays.  */
	Ev::Io<void> on_response_listpays(Msg::ResponseListpays const& r) {
		auto status = r.status;

		/* If it succeeded, trigger on_pay_success.  */
		if (status == Msg::StatusListpays_success)
			return on_pay_success( r.payment_hash
					     , r.amount_sent
					     );

		if (status != Msg::StatusListpays_failed)
			return Ev::lift();
		auto hash = r.payment_hash;
		return db.transact().then([this, hash](Sqlite3::Tx tx) {
			/* Check if it is in our table.  */
			auto check = tx.query(R"QRY(
			SELECT uuid
			  FROM "SwapManager"
			 WHERE payment_hash = :hash
			     ;
			)QRY")
				.bind(":hash", std::string(hash))
				.execute();
			auto found = false;
			auto uuid = Uuid();
			for (auto& r : check) {
				found = true;
				uuid = Uuid(r.get<std::string>(0));
			}
			auto revealed = found && is_revealed(tx, hash);
			/* `listpays` reports the failure again at
			 * every check, so warn only the first time.  */
			auto first_failure = revealed
					  && mark_failure_logged(tx, hash);
			tx.commit();

			/* Not in our table.  */
			if (!found)
				return Ev::lift();

			/* The provider has the preimage: a smaller
			 * amount would pay for the same need again.
			 * The claim is still pushed, and the swap is
			 * given up at the claim horizon if it never
			 * lands.  */
			if (revealed)
				return Boss::log( bus
						, first_failure ? Warn : Debug
						, "SwapManager: Swap %s: "
						  "payment failed after the "
						  "preimage was revealed; "
						  "not retried."
						, std::string(uuid).c_str()
						);

			/* Lower it or fail!  */
			return shrink_or_abandon(uuid);
		});
	}

	/* Check for funds appearing onchain when the swap completes.  */
	std::queue<std::pair<std::string, Ln::Amount>> onchain_funds;
	Ev::Io<void> on_listfunds_result(Msg::ListfundsResult const& r) {
		auto outputs = r.outputs;
		return Ev::lift().then([this, outputs]() {
			auto was_empty = onchain_funds.empty();
			/* Iterate over the outputs array.  */
			for (auto out : outputs)
				onchain_funds.push(std::make_pair(
					std::string(out["address"]),
					Ln::Amount::object(out["amount_msat"]
					)
				));

			if (was_empty)
				return Boss::concurrent(loop_onchain_funds());
			return Ev::lift();
		});
	}
	Ev::Io<void> loop_onchain_funds() {
		return Ev::yield().then([this]() {
			return db.transact();
		}).then([this](Sqlite3::Tx tx) {
			if (onchain_funds.empty())
				return Ev::lift();

			auto fund = std::move(onchain_funds.front());
			onchain_funds.pop();

			auto check = tx.query(R"QRY(
			SELECT uuid, payment_hash
			  FROM "SwapManager"
			 WHERE address = :address
			   AND state = :state
			)QRY")
				.bind(":address", fund.first)
				.bind(":state", (int)AwaitingResult)
				.execute();
			auto found = false;
			auto uuid = Uuid();
			auto hash = Sha256::Hash();
			for (auto& r : check) {
				found = true;
				uuid = Uuid(r.get<std::string>(0));
				hash = Sha256::Hash(r.get<std::string>(1));
			}

			auto act = Ev::lift();
			if (found) {
				/* Get provider name.  */
				auto fetch_pn = tx.query(R"QRY(
				SELECT name
				  FROM "SwapManager_provider"
				 WHERE uuid = :uuid
				     ;
				)QRY")
					.bind(":uuid", std::string(uuid))
					.execute();
				auto provider_name = std::string("<Unknown>");
				for (auto& r : fetch_pn) {
					provider_name = r.get<std::string>(0);
					break;
				}

				act += Boss::concurrent(
					on_onchain_funds_seen( hash
							     , fund.second
							     , provider_name
							     )
				);

				/* Remove it.  */
				tx.query(R"QRY(
				DELETE FROM "SwapManager"
				 WHERE uuid = :uuid
				     ;
				)QRY")
					.bind(":uuid", std::string(uuid))
					.execute();
				tx.query(R"QRY(
				DELETE FROM "SwapManager_comp_reveal"
				 WHERE payment_hash = :hash
				     ;
				)QRY")
					.bind(":hash", std::string(hash))
					.execute();

				/* Construct action to log it
				 * and broadcast.  */
				auto sh_tx = std::make_shared<Sqlite3::Tx>(
					std::move(tx)
				);
				auto amount = fund.second;
				act += Boss::log( bus, Info
						, "SwapManager: "
						  "Swap %s completed "
						  "with %s onchain.  "
						  "Provider: %s"
						, std::string(uuid)
							.c_str()
						, std::string(amount)
							.c_str()
						, provider_name.c_str()
						);
				act += bus.raise(Msg::SwapResponse{
					sh_tx,
					uuid, true, amount
				}).then([sh_tx]() {
					if (*sh_tx)
						sh_tx->commit();
					return Ev::lift();
				});
				act = Boss::concurrent(std::move(act));
			} else
				tx.commit();

			return std::move(act).then([this]() {
				return loop_onchain_funds();
			});
		});
	}

	Ev::Io<void> on_swap_request(Msg::SwapRequest const& r) {
		return Ev::lift().then([this, r]() {
			auto tx = std::move(*r.dbtx);
			auto uuid = r.id;
			/* Check the uuid is not exist yet.  */
			auto check = tx.query(R"QRY(
			SELECT uuid
			  FROM "SwapManager"
			 WHERE uuid = :uuid
			     ;
			)QRY")
				.bind(":uuid", std::string(uuid))
				.execute();
			for (auto& r : check) {
				(void) r;
				tx.rollback();
				return Boss::log( bus, Error
						, "SwapManager: Swap %s "
						  "duplicated."
						, std::string(uuid).c_str()
						);
			}

			auto amount = r.max_offchain_amount;
			auto min_amount = r.min_offchain_amount;

			/* Make new entry.  */
			tx.query(R"QRY(
			INSERT INTO "SwapManager"
			      ( uuid
			      , amount
			      , min_amount
			      , state
			      )
			VALUES( :uuid
			      , :amount
			      , :min_amount
			      , :state
			      );
			)QRY")
				.bind(":uuid", std::string(uuid))
				.bind(":amount"
				     , amount.to_msat()
				     )
				.bind(":min_amount"
				     , min_amount.to_msat()
				     )
				.bind(":state", (int)NeedsOnchainAddress)
				.execute();
			tx.commit();

			needs_address.push(uuid);
			return Boss::log( bus, Info
					, "SwapManager: Swap %s started "
					  "for %s."
					, std::string(uuid).c_str()
					, std::string(amount).c_str()
					).then([this]() {
				return Boss::concurrent(
					process_needs_address()
				);
			});
		});
	}


	/* Records that the preimage of the swap paying `hash`
	 * is out, in the provider's own transaction.  */
	void on_preimage_revealed( Sqlite3::Tx& tx
				 , Sha256::Hash const& hash
				 ) {
		tx.query(R"QRY(
		INSERT OR IGNORE INTO "SwapManager_comp_reveal"(payment_hash)
		VALUES(:hash);
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
	}
	bool is_revealed(Sqlite3::Tx& tx, Sha256::Hash const& hash) {
		auto fetch = tx.query(R"QRY(
		SELECT 1
		  FROM "SwapManager_comp_reveal"
		 WHERE payment_hash = :hash
		     ;
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
		for (auto& r : fetch) {
			(void) r;
			return true;
		}
		return false;
	}
	/* Whether this is the first failed payment logged for the
	 * revealed swap paying `hash`; marks it logged.  */
	bool mark_failure_logged(Sqlite3::Tx& tx, Sha256::Hash const& hash) {
		auto fetch = tx.query(R"QRY(
		SELECT failure_logged
		  FROM "SwapManager_comp_reveal"
		 WHERE payment_hash = :hash
		     ;
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
		auto logged = true;
		for (auto& r : fetch)
			logged = r.get<std::uint64_t>(0) != 0;
		if (logged)
			return false;
		tx.query(R"QRY(
		UPDATE "SwapManager_comp_reveal"
		   SET failure_logged = 1
		 WHERE payment_hash = :hash
		     ;
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
		return true;
	}

	Ev::Io<void> on_block(std::uint32_t height) {
		return db.transact().then([this, height](Sqlite3::Tx tx) {
			/* Swaps past their timeout.  One whose preimage
			 * is out, whether `listpays` has seen the
			 * payment complete yet or not, has its claim
			 * still pushed past the timeout, for as long as
			 * the claim handler keeps at it; it is left alone
			 * until then, and after that abandoned, not
			 * retried: a smaller amount helps a payment, and
			 * this one went through.  */
			auto to_shrink = std::vector<Uuid>();
			auto to_abandon = std::vector<Uuid>();
			auto fetch = tx.query(R"QRY(
			SELECT S.uuid
			     , ( P.payment_hash IS NOT NULL
			      OR R.payment_hash IS NOT NULL
			       )
			  FROM "SwapManager" AS S
			  LEFT JOIN "SwapManager_comp_pay" AS P
			    ON P.payment_hash = S.payment_hash
			  LEFT JOIN "SwapManager_comp_reveal" AS R
			    ON R.payment_hash = S.payment_hash
			 WHERE S.state = :state
			   AND ( ( P.payment_hash IS NULL
			       AND R.payment_hash IS NULL
			       AND S.timeout <= :height
			         )
			      OR S.timeout + :horizon <= :height
			       )
			     ;
			)QRY")
				.bind(":height", height)
				.bind(":horizon", Boltz::claim_blocks_past_timeout)
				.bind(":state", (int)AwaitingResult)
				.execute();
			for (auto& r : fetch) {
				auto uuid = Uuid(r.get<std::string>(0));
				if (r.get<bool>(1))
					to_abandon.push_back(uuid);
				else
					to_shrink.push_back(uuid);
			}
			tx.commit();

			auto shrink = [this](Uuid uuid) {
				return Boss::log( bus, Warn
						, "SwapManager: Swap %s "
						  "timed out."
						, std::string(uuid).c_str()
						).then([this, uuid]() {
					return shrink_or_abandon(uuid);
				});
			};
			auto abandon = [this](Uuid uuid) {
				return Boss::log( bus, Warn
						, "SwapManager: Swap %s was "
						  "paid, but its claim did not "
						  "confirm within %u blocks "
						  "past the timeout; given up."
						, std::string(uuid).c_str()
						, (unsigned) Boltz::claim_blocks_past_timeout
						).then([this]() {
					return db.transact();
				}).then([this, uuid](Sqlite3::Tx tx) {
					return abandon_paid_swap(std::move(tx), uuid);
				});
			};
			return Ev::foreach(shrink, std::move(to_shrink)
			).then([abandon, to_abandon]() {
				return Ev::foreach(abandon, to_abandon);
			});
		});
	}

	Ev::Io<void> on_solicit_status() {
		return db.transact().then([this](Sqlite3::Tx tx) {
			auto out = Json::Out();
			auto arr = out.start_array();

			auto fetch = tx.query(R"QRY(
			SELECT uuid -- 0
			     , amount -- 1
			     , min_amount -- 2
			     , state -- 3
			     , address -- 4
			     , payment_hash -- 5
			     , timeout -- 6
			  FROM "SwapManager";
			)QRY").execute();
			for (auto& r : fetch) {
				auto obj = arr.start_object();

				obj.field("uuid", r.get<std::string>(0));
				obj.field("amount", r.get<std::uint64_t>(1));
				obj.field("min_amount"
					 , r.get<std::uint64_t>(2)
					 );
				obj.field("state", r.get<int>(3));
				auto state = State(r.get<int>(3));
				if (state != NeedsOnchainAddress)
					obj.field("address"
						 , r.get<std::string>(4)
						 );
				if (state == AwaitingResult) {
					obj.field("hash"
						 , r.get<std::string>(5)
						 );
					obj.field("timeout"
						 , r.get<std::uint32_t>(6)
						 );
				}

				obj.end_object();
			}

			arr.end_array();

			return bus.raise(Msg::ProvideStatus{
				"swap_manager", std::move(out)
			});
		});
	}

	Ev::Io<void>
	on_pay_success( Sha256::Hash const& hash
		      , Ln::Amount amount_sent
		      ) {
		return db.transact().then([ this
					  , hash
					  , amount_sent
					  ](Sqlite3::Tx tx) {
			/* First, check if it was already seen onchain.  */
			auto check_comp = tx.query(R"QRY(
			SELECT amount_received, provider_name
			  FROM "SwapManager_comp_onchain"
			 WHERE payment_hash = :hash
			     ;
			)QRY")
				.bind(":hash", std::string(hash))
				.execute()
				;
			auto found_comp = false;
			auto amount_received = Ln::Amount::sat(0);
			auto provider_name = std::string();
			for (auto& r : check_comp) {
				found_comp = true;
				amount_received = Ln::Amount::msat(
					r.get<std::uint64_t>(0)
				);
				provider_name = r.get<std::string>(1);
			}
			if (found_comp) {
				/* Delete the completion record.  */
				tx.query(R"QRY(
				DELETE FROM "SwapManager_comp_onchain"
				 WHERE payment_hash = :hash
				)QRY")
					.bind(":hash", std::string(hash))
					.execute()
					;
				/* Broadcast, handing over the database
				 * transaction.  */
				return broadcast_completed(
					std::move(tx),
					amount_sent,
					amount_received,
					provider_name
				);
			}

			/* Otherwise create a record that it was seen
			 * paid.  */
			tx.query(R"QRY(
			INSERT OR IGNORE
			  INTO "SwapManager_comp_pay"
			VALUES( :hash
			      , :amount_sent
			      );
			)QRY")
				.bind(":hash", std::string(hash))
				.bind(":amount_sent", amount_sent.to_msat())
				.execute()
				;

			tx.commit();
			return Ev::lift();
		});
	}

	Ev::Io<void>
	on_onchain_funds_seen( Sha256::Hash const& hash
			     , Ln::Amount amount_received
			     , std::string const& provider_name
			     ) {
		return db.transact().then([ this
					  , hash
					  , amount_received
					  , provider_name
					  ](Sqlite3::Tx tx) {
			/* First, check if it was already seen on outgoing
			 * pay.
			 */
			auto check_comp = tx.query(R"QRY(
			SELECT amount_sent
			  FROM "SwapManager_comp_pay"
			 WHERE payment_hash = :hash
			     ;
			)QRY")
				.bind(":hash", std::string(hash))
				.execute()
				;
			auto found_comp = false;
			auto amount_sent = Ln::Amount::sat(0);
			for (auto& r : check_comp) {
				found_comp = true;
				amount_sent = Ln::Amount::msat(
					r.get<std::uint64_t>(0)
				);
			}
			if (found_comp) {
				/* Delete the completion record.  */
				tx.query(R"QRY(
				DELETE FROM "SwapManager_comp_pay"
				 WHERE payment_hash = :hash
				     ;
				)QRY")
					.bind(":hash", std::string(hash))
					.execute()
					;
				/* Broadcast, handing over the database
				 * transaction.
				 */
				return broadcast_completed(
					std::move(tx),
					amount_sent,
					amount_received,
					provider_name
				);
			}

			/* Otherwise create a completion record that we
			 * have seen it onchain.
			 */
			tx.query(R"QRY(
			INSERT OR IGNORE INTO "SwapManager_comp_onchain"
			VALUES( :hash
			      , :amount_received
			      , :provider_name
			      );
			)QRY")
				.bind(":hash", std::string(hash))
				.bind( ":amount_received"
				     , amount_received.to_msat()
				     )
				.bind(":provider_name", provider_name)
				.execute()
				;

			tx.commit();
			return Ev::lift();
		});
	}

	Ev::Io<void>
	broadcast_completed( Sqlite3::Tx tx
			   , Ln::Amount amount_sent
			   , Ln::Amount amount_received
			   , std::string const& provider_name
			   ) {
		auto sh_tx = std::make_shared<Sqlite3::Tx>(
			std::move(tx)
		);
		auto act = Ev::lift();
		act += Boss::log( bus, Info
				, "SwapManager: Sent %s on Lightning, got %s onchain.  "
				, std::string(amount_sent).c_str()
				, std::string(amount_received).c_str()
				);
		act += bus.raise(Msg::SwapCompleted{
			sh_tx, amount_sent, amount_received,
			provider_name
		});
		return std::move(act).then([sh_tx]() {
			if (*sh_tx)
				sh_tx->commit();
			return Ev::lift();
		});
	}
};


SwapManager::SwapManager(SwapManager&&) =default;
SwapManager& SwapManager::operator=(SwapManager&&) =default;
SwapManager::~SwapManager() =default;

SwapManager::SwapManager(S::Bus& bus
			) : pimpl(Util::make_unique<Impl>(bus))
			  { }

void SwapManager::set_stall_timeout_secs(double secs) {
	pimpl->set_stall_timeout_secs(secs);
}

}}
