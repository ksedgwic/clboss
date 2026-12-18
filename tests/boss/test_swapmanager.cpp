#undef NDEBUG
#include"Boltz/claim_blocks_past_timeout.hpp"
#include"Boss/Mod/SwapManager.hpp"
#include"Boss/Msg/AcceptSwapQuotation.hpp"
#include"Boss/Msg/Block.hpp"
#include"Boss/Msg/DbResource.hpp"
#include"Boss/Msg/JsonCout.hpp"
#include"Boss/Msg/ListfundsResult.hpp"
#include"Boss/Msg/ManifestOption.hpp"
#include"Boss/Msg/Manifestation.hpp"
#include"Boss/Msg/PayInvoice.hpp"
#include"Boss/Msg/Option.hpp"
#include"Boss/Msg/ProvideSwapQuotation.hpp"
#include"Boss/Msg/RequestNewaddr.hpp"
#include"Boss/Msg/ResponseListpays.hpp"
#include"Boss/Msg/ResponseNewaddr.hpp"
#include"Boss/Msg/SolicitSwapQuotation.hpp"
#include"Boss/Msg/SwapCreation.hpp"
#include"Boss/Msg/SwapPreimageRevealed.hpp"
#include"Boss/Msg/SwapRequest.hpp"
#include"Boss/Msg/SwapResponse.hpp"
#include"Boss/Msg/Timer10Minutes.hpp"
#include"Ev/Io.hpp"
#include"Ev/foreach.hpp"
#include"Ev/start.hpp"
#include"Ev/yield.hpp"
#include"Jsmn/Object.hpp"
#include"Json/Out.hpp"
#include"Ln/Amount.hpp"
#include"Ln/NodeId.hpp"
#include"S/Bus.hpp"
#include"Sqlite3.hpp"
#include"Util/make_unique.hpp"
#include"Uuid.hpp"
#include<algorithm>
#include<assert.h>
#include<iostream>
#include<memory>
#include<queue>
#include<set>
#include<sstream>
#include<unordered_map>
#include<unordered_set>
#include<vector>

namespace {

/*-----------------------------------------------------------------------------
Mocks
-----------------------------------------------------------------------------*/

/* Warn lines about a payment that failed after the reveal.  */
std::size_t warns_failed_after_reveal = 0;
/* Warn lines about a quotation above the fee limit.  */
std::size_t warns_quotation_not_taken = 0;
/* Lines about `clboss-swap-selection`: a value refused, at warn and
 * at error level, and a value taken.  */
std::size_t warns_selection_refused = 0;
std::size_t errors_selection_refused = 0;
std::size_t infos_selection_taken = 0;

class MockLog {
public:
	MockLog(S::Bus& bus) {
		bus.subscribe<Boss::Msg::JsonCout
			     >([](Boss::Msg::JsonCout const& j) {
			auto out = j.obj.output();
			std::cout << out << std::endl;
			if (out.find("\"level\": \"warn\"") != std::string::npos
			 && out.find("failed after the preimage was revealed")
			    != std::string::npos)
				++warns_failed_after_reveal;
			if (out.find("\"level\": \"warn\"") != std::string::npos
			 && out.find("clboss-swap-max-provider-fee-ppm; not taken")
			    != std::string::npos)
				++warns_quotation_not_taken;
			if (out.find("clboss-swap-selection must be")
			    != std::string::npos) {
				if (out.find("\"level\": \"warn\"")
				    != std::string::npos)
					++warns_selection_refused;
				if (out.find("\"level\": \"error\"")
				    != std::string::npos)
					++errors_selection_refused;
			}
			if (out.find("\"level\": \"info\"") != std::string::npos
			 && out.find("swap service selection: ")
			    != std::string::npos)
				++infos_selection_taken;
			return Ev::lift();
		});
	}
};
class MockNewaddr {
private:
	std::queue<std::string> addresses;
	bool swallow_next_flag = false;
	bool hold_next_flag = false;
	std::vector<Boss::Msg::RequestNewaddr> held;
	S::Bus& bus;
public:
	MockNewaddr(S::Bus& bus_) : bus(bus_) {
		bus.subscribe<Boss::Msg::RequestNewaddr
			     >([ this
			       ](Boss::Msg::RequestNewaddr const& r) {
			/* Simulate the newaddr chain dying mid-flight:
			 * no response ever arrives.  */
			if (swallow_next_flag) {
				swallow_next_flag = false;
				return Ev::lift();
			}
			/* Answered later, by answer_held.  */
			if (hold_next_flag) {
				hold_next_flag = false;
				held.push_back(r);
				return Ev::lift();
			}
			assert(!addresses.empty());
			auto addr = addresses.front();
			addresses.pop();
			return bus.raise(Boss::Msg::ResponseNewaddr{
				addr, r.requester, r.round
			});
		});
	}
	void add(std::string addr) {
		addresses.emplace(std::move(addr));
	}
	void swallow_next() { swallow_next_flag = true; }
	void hold_next() { hold_next_flag = true; }
	/* Answer the i-th held request, as late as the test likes.  */
	Ev::Io<void> answer_held(std::size_t i, std::string addr) {
		assert(i < held.size());
		auto r = held[i];
		return bus.raise(Boss::Msg::ResponseNewaddr{
			std::move(addr), r.requester, r.round
		});
	}
	void clear_held() { held.clear(); }
	bool empty() const { return addresses.empty(); }
};
struct MockProvider {};
std::vector<std::unique_ptr<MockProvider>> providers;
class MockSwapQuotation {
private:
	/* A vector, since we want to check what happens when multiple
	 * quotations exist.
	 */
	std::queue<std::vector<Ln::Amount>> fees;
public:
	MockSwapQuotation(S::Bus& bus) {
		using Boss::Msg::ProvideSwapQuotation;
		using Boss::Msg::SolicitSwapQuotation;
		bus.subscribe<SolicitSwapQuotation
			     >([ this
			       , &bus
			       ](SolicitSwapQuotation const& s) {
			assert(!fees.empty());
			auto set = std::move(fees.front());
			fees.pop();

			/* Ensure there are enough providers.  */
			while (set.size() > providers.size()) {
				providers.push_back(
					Util::make_unique<MockProvider>()
				);
			}
			/* Create the messages.  */
			auto messages = std::vector<ProvideSwapQuotation>();
			for (auto i = std::size_t(0); i < set.size(); ++i) {
				messages.emplace_back(ProvideSwapQuotation{
					set[i],
					s.solicitor,
					providers[i].get(),
					"MockSwapQuotation",
					s.round
				});
			}
			/* Send them.  */
			auto f = [&bus](ProvideSwapQuotation q) {
				return bus.raise(std::move(q));
			};
			return Ev::foreach(f, std::move(messages));
		});
	}

	void add(std::vector<Ln::Amount> set) {
		fees.emplace(std::move(set));
	}
	bool empty() const { return fees.empty(); }
};

class MockSwapCreation {
public:
	struct Entry {
		/* The expected address, if not match, fail.  */
		std::string address;
		/* Details.  */
		bool success;
		std::string invoice;
		Sha256::Hash hash;
		std::uint32_t timeout;
	};
private:
	std::queue<Entry> entries;
	std::set<std::string> invoices;
	bool hold_next_flag = false;
	std::vector<Boss::Msg::AcceptSwapQuotation> held;
	S::Bus& bus;
public:
	/* The providers whose quotations were accepted, in order.  */
	std::vector<void*> accepted;
	/* The fee limit each of those was accepted under.  */
	std::vector<std::int64_t> accepted_max_fee_ppm;

	MockSwapCreation(S::Bus& bus_) : bus(bus_) {
		using Boss::Msg::AcceptSwapQuotation;
		using Boss::Msg::PayInvoice;
		using Boss::Msg::SwapCreation;
		bus.subscribe<AcceptSwapQuotation
			     >([ this
			       ](AcceptSwapQuotation const& q) {
			/* Answered later, by answer_held.  */
			if (hold_next_flag) {
				hold_next_flag = false;
				held.push_back(q);
				return Ev::lift();
			}
			assert(!entries.empty());
			auto entry = std::move(entries.front());
			entries.pop();

			/* Validate.  */
			assert(q.onchain_address == entry.address);
			auto found = false;
			for (auto const& p : providers) {
				if (p.get() == q.provider) {
					found = true;
					break;
				}
			}
			assert(found);
			accepted.push_back(q.provider);
			accepted_max_fee_ppm.push_back(q.max_fee_ppm);

			/* If success, add invoice to set of invoices
			 * we expect.  */
			if (entry.success)
				invoices.insert(entry.invoice);

			return bus.raise(SwapCreation{
				entry.success,
				entry.invoice, entry.hash, entry.timeout,
				q.solicitor, q.provider, q.round
			});
		});
		bus.subscribe<PayInvoice
			     >([this](PayInvoice const& p) {
			auto it = invoices.find(p.invoice);
			assert(it != invoices.end());
			invoices.erase(it);
			return Ev::lift();
		});
	}

	void add(Entry e) {
		entries.emplace(std::move(e));
	}
	void hold_next() { hold_next_flag = true; }
	/* Answer the i-th held request.  Its invoice is expected to
	 * be paid only if `expect_paid`; a PayInvoice of any other
	 * fails the test.  */
	Ev::Io<void> answer_held( std::size_t i, Entry e
				, bool expect_paid
				) {
		assert(i < held.size());
		auto q = held[i];
		assert(q.onchain_address == e.address);
		if (e.success && expect_paid)
			invoices.insert(e.invoice);
		return bus.raise(Boss::Msg::SwapCreation{
			e.success,
			e.invoice, e.hash, e.timeout,
			q.solicitor, q.provider, q.round
		});
	}
	void clear_held() { held.clear(); }
	bool okay() const {
		return entries.empty() && invoices.empty();
	}
};
class MockListfunds {
private:
	S::Bus& bus;
public:
	MockListfunds(S::Bus& bus_) : bus(bus_) { }
	Ev::Io<void>
	listfunds(std::vector<std::pair< std::string
					, Ln::Amount
					>> const& addr_amount) {
		/* Generate first via Json::Out.  */
		auto outputs = Json::Out();
		auto arr = outputs.start_array();
		for (auto const& e : addr_amount) {
			auto obj = arr.start_object();
			obj.field("address", e.first);
			obj.field("amount_msat", std::string(e.second));
			obj.end_object();
		}
		arr.end_array();
		/* Convert to Jsmn::Object.  */
		auto outputs_s = outputs.output();
		auto is = std::istringstream(std::move(outputs_s));
		auto outputs_j = Jsmn::Object();
		is >> outputs_j;

		return bus.raise(Boss::Msg::ListfundsResult{
			std::move(outputs_j), Jsmn::Object()
		});
	}
};
class MockRequester {
private:
	S::Bus& bus;
	Sqlite3::Db db;
	std::unordered_set<Uuid> pendings;
	std::unordered_map<Uuid, bool> finished;

public:
	MockRequester(S::Bus& bus_) : bus(bus_) {
		bus.subscribe<Boss::Msg::DbResource
			     >([this](Boss::Msg::DbResource const& r) {
			db = r.db;
			return Ev::lift();
		});
		bus.subscribe<Boss::Msg::SwapResponse
			     >([this](Boss::Msg::SwapResponse const& r) {
			auto tx = std::move(*r.dbtx);

			auto it = pendings.find(r.id);
			assert(it != pendings.end());
			pendings.erase(it);

			auto it_m = finished.find(r.id);
			assert(it_m == finished.end());
			finished[r.id] = r.success;

			tx.commit();
			return Ev::lift();
		});
	}

	Ev::Io<void> start_swap(Uuid uuid, Ln::Amount min, Ln::Amount max) {
		return db.transact().then([this, uuid, min, max
					  ](Sqlite3::Tx tx) {
			pendings.insert(uuid);
			auto sh_tx = std::make_shared<Sqlite3::Tx>(
				std::move(tx)
			);
			return bus.raise(Boss::Msg::SwapRequest{
				sh_tx, uuid, min, max
			}).then([sh_tx]() {
				assert(sh_tx);
				assert(!*sh_tx);
				return Ev::lift();
			});
		});
	}

	void expect_finished(Uuid uuid, bool expect_success) {
		auto it = finished.find(uuid);
		assert(it != finished.end());
		assert(it->second == expect_success);
	}
	void expect_pending(Uuid uuid) {
		assert(pendings.find(uuid) != pendings.end());
		assert(finished.find(uuid) == finished.end());
	}
};

Ev::Io<void> wait() {
	auto act = Ev::yield();
	for (auto i = std::size_t(0); i < 200; ++i)
		act = std::move(act).then([]() { return Ev::yield(); });
	return act;
}

/*-----------------------------------------------------------------------------
Test Harness
-----------------------------------------------------------------------------*/

S::Bus bus;
Sqlite3::Db db(":memory:");
MockLog logger(bus);
MockNewaddr addresses(bus);
MockSwapQuotation quotations(bus);
MockSwapCreation swapsetups(bus);
MockListfunds onchain(bus);
MockRequester requester(bus);
/* Object under test.  */
Boss::Mod::SwapManager swapper(bus);

/* Payment records on the given hash.  */
Ev::Io<std::uint64_t> count_comp_pay(Sha256::Hash hash) {
	return db.transact().then([hash](Sqlite3::Tx tx) {
		auto fetch = tx.query(R"QRY(
		SELECT COUNT(*)
		  FROM "SwapManager_comp_pay"
		 WHERE payment_hash = :hash
		     ;
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
		auto count = std::uint64_t(0);
		for (auto& r : fetch)
			count = r.get<std::uint64_t>(0);
		tx.commit();
		return Ev::lift(count);
	});
}

/* Reveal records on the given hash.  */
Ev::Io<std::uint64_t> count_comp_reveal(Sha256::Hash hash) {
	return db.transact().then([hash](Sqlite3::Tx tx) {
		auto fetch = tx.query(R"QRY(
		SELECT COUNT(*)
		  FROM "SwapManager_comp_reveal"
		 WHERE payment_hash = :hash
		     ;
		)QRY")
			.bind(":hash", std::string(hash))
			.execute();
		auto count = std::uint64_t(0);
		for (auto& r : fetch)
			count = r.get<std::uint64_t>(0);
		tx.commit();
		return Ev::lift(count);
	});
}

/* What the provider does at the reveal: raise the message in its
 * own transaction, then commit it.  */
Ev::Io<void> reveal(Sha256::Hash hash) {
	return db.transact().then([hash](Sqlite3::Tx tx) {
		auto sh_tx = std::make_shared<Sqlite3::Tx>(std::move(tx));
		return bus.raise(Boss::Msg::SwapPreimageRevealed{
			sh_tx, hash
		}).then([sh_tx]() {
			if (*sh_tx)
				sh_tx->commit();
			return Ev::lift();
		});
	});
}

/*-----------------------------------------------------------------------------
Tests
-----------------------------------------------------------------------------*/

Ev::Io<void> test_simple() {

	Uuid uuid = Uuid::random();

	return Ev::lift().then([&, uuid]() {
		addresses.add("address1");
		quotations.add({Ln::Amount::sat(1000), Ln::Amount::sat(100)});
		/* Fail the first provider, but succeed the next one.  */
		swapsetups.add({"address1", false, "", Sha256::Hash(), 0});
		swapsetups.add({"address1", true, "invoice1"
			       , Sha256::Hash("ec8103d3f57a561fd213bf6bb45b2cd0e1b37738232c7d1fd13b1a7729bf0982")
			       , 12345
			       });

		return requester.start_swap( uuid
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([&]() {
		return wait();
	}).then([&]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());

		return onchain.listfunds({ { "unrelated-address"
					   , Ln::Amount::sat(42)
					   }
					 });
	}).then([&]() {
		return onchain.listfunds({ { "unrelated-address"
					   , Ln::Amount::sat(42)
					   }
					 , { "address1"
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([&]() {
		return wait();
	}).then([&, uuid]() {
		requester.expect_finished(uuid, true);
		return Ev::lift();
	});
}

/* A newaddr chain that never responds must not wedge the address
 * loop forever: the periodic tick's watchdog clears the stuck
 * serialization flag and the restarted loop retries the swap.  */
Ev::Io<void> test_stall_recovery() {

	Uuid uuid = Uuid::random();

	return Ev::lift().then([&, uuid]() {
		/* Make the watchdog fire on the next tick.  */
		swapper.set_stall_timeout_secs(0.0);

		/* The address request will get no response, wedging
		 * the loop with its flag set.  */
		addresses.swallow_next();
		return requester.start_swap( uuid
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([&]() {
		return wait();
	}).then([&]() {
		/* Stock the mocks for the retry, then tick: the
		 * watchdog resets the flag and the restarted loop
		 * re-requests an address.  */
		addresses.add("address2");
		quotations.add({Ln::Amount::sat(1000)});
		swapsetups.add({"address2", true, "invoice2"
			       , Sha256::Hash("ec8103d3f57a561fd213bf6bb45b2cd0e1b37738232c7d1fd13b1a7729bf0983")
			       , 23456
			       });
		return bus.raise(Boss::Msg::Timer10Minutes{});
	}).then([&]() {
		return wait();
	}).then([&]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());

		return onchain.listfunds({ { "address2"
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([&]() {
		return wait();
	}).then([&, uuid]() {
		requester.expect_finished(uuid, true);
		return Ev::lift();
	});
}

/* Swaps at their timeout.  One whose payment succeeded has its
 * preimage out and its claim still pushed: it is left alone at the
 * timeout, completes when the funds arrive, and is given up only
 * past the claim horizon.  One not paid is retried at the timeout
 * as before.  The quotation and setup mocks fail on any retry that
 * is not queued, so a retry out of turn fails the test.  */
Ev::Io<void> test_timeout_after_payment() {
	/* Constants, so the lambdas below need not capture them.  */
	auto constexpr horizon = Boltz::claim_blocks_past_timeout;
	auto constexpr timeout = std::uint32_t(20000);
	auto const hash_late = Sha256::Hash("1111111111111111111111111111111111111111111111111111111111111111");
	auto const hash_lost = Sha256::Hash("2222222222222222222222222222222222222222222222222222222222222222");
	auto const hash_unpaid = Sha256::Hash("3333333333333333333333333333333333333333333333333333333333333333");
	auto const hash_retry = Sha256::Hash("4444444444444444444444444444444444444444444444444444444444444444");
	auto const paid = [](Sha256::Hash hash) {
		return bus.raise(Boss::Msg::ResponseListpays{
			hash, Boss::Msg::StatusListpays_success, Ln::NodeId()
		      , Ln::Amount::btc(0.012), Ln::Amount::btc(0.012)
		});
	};
	Uuid paid_late = Uuid::random();
	Uuid paid_lost = Uuid::random();
	Uuid unpaid = Uuid::random();

	return Ev::lift().then([paid_late, hash_late]() {
		/* Paid, and the claim lands after the timeout.  */
		addresses.add("address-late");
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-late", true, "invoice-late"
			       , hash_late, timeout
			       });
		return requester.start_swap( paid_late
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([paid, hash_late]() {
		assert(swapsetups.okay());
		return paid(hash_late);
	}).then([]() {
		return wait();
	}).then([]() {
		return bus.raise(Boss::Msg::Block{timeout});
	}).then([]() {
		return wait();
	}).then([paid_late]() {
		requester.expect_pending(paid_late);
		return onchain.listfunds({ { "address-late"
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([]() {
		return wait();
	}).then([paid_late, paid_lost, hash_lost]() {
		requester.expect_finished(paid_late, true);

		/* Paid, and the claim never lands.  */
		addresses.add("address-lost");
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-lost", true, "invoice-lost"
			       , hash_lost, timeout
			       });
		return requester.start_swap( paid_lost
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([paid, hash_lost]() {
		assert(swapsetups.okay());
		return paid(hash_lost);
	}).then([]() {
		return wait();
	}).then([]() {
		return bus.raise(Boss::Msg::Block{timeout + horizon - 1});
	}).then([]() {
		return wait();
	}).then([paid_lost]() {
		requester.expect_pending(paid_lost);
		return bus.raise(Boss::Msg::Block{timeout + horizon});
	}).then([]() {
		return wait();
	}).then([paid_lost, hash_lost]() {
		requester.expect_finished(paid_lost, false);
		/* Its payment record went with it.  */
		return count_comp_pay(hash_lost);
	}).then([unpaid, hash_unpaid, hash_retry](std::uint64_t records) {
		assert(records == 0);

		/* Not paid at the timeout: retried on the same
		 * address with the second queued setup.  The address
		 * is a fresh one: the abandoned swap's stays out of
		 * the pool, since its claim can still land there.  */
		addresses.add("address-unpaid");
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-unpaid", true, "invoice-unpaid"
			       , hash_unpaid, timeout
			       });
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-unpaid", true, "invoice-retry"
			       , hash_retry, timeout + 100
			       });
		return requester.start_swap( unpaid
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([]() {
		return bus.raise(Boss::Msg::Block{timeout});
	}).then([]() {
		return wait();
	}).then([unpaid]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		requester.expect_pending(unpaid);

		/* The abandoned swap's claim lands after all: the
		 * funds are ours, and no swap is credited.  */
		return onchain.listfunds({ { "address-lost"
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([]() {
		return wait();
	}).then([unpaid]() {
		requester.expect_pending(unpaid);
		return Ev::lift();
	});
}

/* Swaps whose preimage is out but whose payment `listpays` has not
 * seen complete.  The provider can settle the payment from the
 * reveal on, so each counts as paid: one still pending at the
 * timeout is left alone and given up at the claim horizon, and one
 * whose payment fails is not retried.  No retry is queued, so the
 * quotation and setup mocks fail the test on any retry.  The
 * timeouts stay below the swap left pending by the test above.  */
Ev::Io<void> test_timeout_after_reveal() {
	auto constexpr horizon = Boltz::claim_blocks_past_timeout;
	auto constexpr timeout = std::uint32_t(19000);
	auto const hash_pending = Sha256::Hash("acacacacacacacacacacacacacacacacacacacacacacacacacacacacacacacac");
	auto const hash_failed = Sha256::Hash("adadadadadadadadadadadadadadadadadadadadadadadadadadadadadadadad");
	Uuid pending = Uuid::random();
	Uuid failed = Uuid::random();

	return Ev::lift().then([pending, failed, hash_pending, hash_failed]() {
		addresses.add("address-pending");
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-pending", true, "invoice-pending"
			       , hash_pending, timeout
			       });
		addresses.add("address-failed");
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-failed", true, "invoice-failed"
			       , hash_failed, timeout
			       });
		return requester.start_swap( pending
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   ).then([failed]() {
			return requester.start_swap( failed
						   , Ln::Amount::btc(0.001)
						   , Ln::Amount::btc(0.012)
						   );
		});
	}).then([]() {
		return wait();
	}).then([hash_pending, hash_failed]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		return reveal(hash_pending).then([hash_failed]() {
			return reveal(hash_failed);
		});
	}).then([hash_failed]() {
		/* The payment fails after the reveal.  */
		return bus.raise(Boss::Msg::ResponseListpays{
			hash_failed, Boss::Msg::StatusListpays_failed
		      , Ln::NodeId(), Ln::Amount(), Ln::Amount()
		});
	}).then([]() {
		return wait();
	}).then([hash_failed]() {
		/* And is reported again at the next check.  */
		return bus.raise(Boss::Msg::ResponseListpays{
			hash_failed, Boss::Msg::StatusListpays_failed
		      , Ln::NodeId(), Ln::Amount(), Ln::Amount()
		});
	}).then([]() {
		return wait();
	}).then([pending, failed]() {
		/* Warned about once.  */
		assert(warns_failed_after_reveal == 1);
		requester.expect_pending(pending);
		requester.expect_pending(failed);
		/* At the timeout, still pending: left alone.  */
		return bus.raise(Boss::Msg::Block{timeout});
	}).then([]() {
		return wait();
	}).then([pending, failed]() {
		requester.expect_pending(pending);
		requester.expect_pending(failed);
		return bus.raise(Boss::Msg::Block{timeout + horizon - 1});
	}).then([]() {
		return wait();
	}).then([pending, failed]() {
		requester.expect_pending(pending);
		requester.expect_pending(failed);
		return bus.raise(Boss::Msg::Block{timeout + horizon});
	}).then([]() {
		return wait();
	}).then([pending, failed, hash_pending]() {
		requester.expect_finished(pending, false);
		requester.expect_finished(failed, false);
		/* Nothing was retried.  */
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		return count_comp_reveal(hash_pending);
	}).then([hash_failed](std::uint64_t records) {
		/* The reveal records went with the swaps.  */
		assert(records == 0);
		return count_comp_reveal(hash_failed);
	}).then([](std::uint64_t records) {
		assert(records == 0);
		return Ev::lift();
	});
}

/* Set `clboss-swap-selection`; gives the reason if rejected.  */
Ev::Io<std::string> set_selection(char const* json) {
	auto reason = std::make_shared<std::string>();
	return bus.raise(Boss::Msg::Option{
		"clboss-swap-selection", Jsmn::Object::parse_json(json), reason
	}).then([reason]() {
		return Ev::lift(*reason);
	});
}

/* Start a swap that three providers quote 300, 100 and 200 sat for,
 * the first two tried failing to create it, and give the providers
 * in the order they were tried.  */
Ev::Io<std::vector<std::size_t>> tried_order( std::string address
					    , Sha256::Hash hash
					    ) {
	return Ev::lift().then([address, hash]() {
		swapsetups.accepted.clear();
		addresses.add(address);
		quotations.add({ Ln::Amount::sat(300)
			       , Ln::Amount::sat(100)
			       , Ln::Amount::sat(200)
			       });
		swapsetups.add({address, false, "", Sha256::Hash(), 0});
		swapsetups.add({address, false, "", Sha256::Hash(), 0});
		swapsetups.add({ address, true, "invoice-" + address
			       , hash, 30000
			       });
		return requester.start_swap( Uuid::random()
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		auto rv = std::vector<std::size_t>();
		for (auto p : swapsetups.accepted)
			for (auto i = std::size_t(0); i < providers.size(); ++i)
				if (providers[i].get() == p)
					rv.push_back(i);
		assert(rv.size() == 3);
		return Ev::lift(rv);
	});
}

/* `clboss-swap-selection`.  best-rate tries the providers from the
 * lowest fee up.  random and weighted draw the order, so all that
 * holds for them is that each provider is tried once.  A value that
 * is none of the three is rejected and changes nothing.  */
Ev::Io<void> test_selection() {
	auto const each_once = [](std::vector<std::size_t> order) {
		std::sort(order.begin(), order.end());
		return order == std::vector<std::size_t>{0, 1, 2};
	};
	auto const cheapest_first = std::vector<std::size_t>{1, 2, 0};

	return Ev::lift().then([]() {
		warns_selection_refused = 0;
		errors_selection_refused = 0;
		infos_selection_taken = 0;
		return set_selection("\"best-rate\"");
	}).then([](std::string reason) {
		assert(reason.empty());
		/* A value taken is logged.  */
		assert(infos_selection_taken == 1);
		return tried_order("address-best", Sha256::Hash("5555555555555555555555555555555555555555555555555555555555555555"));
	}).then([cheapest_first](std::vector<std::size_t> order) {
		assert(order == cheapest_first);

		return set_selection("\"cheapest\"");
	}).then([](std::string reason) {
		assert(!reason.empty());
		/* A value refused is a warning, as for the other swap
		 * options: an error would show as BROKEN in the
		 * lightningd log.  */
		assert(warns_selection_refused == 1);
		assert(errors_selection_refused == 0);
		assert(infos_selection_taken == 1);
		return tried_order("address-kept", Sha256::Hash("6666666666666666666666666666666666666666666666666666666666666666"));
	}).then([cheapest_first](std::vector<std::size_t> order) {
		assert(order == cheapest_first);

		return set_selection("\"random\"");
	}).then([](std::string reason) {
		assert(reason.empty());
		return tried_order("address-random", Sha256::Hash("7777777777777777777777777777777777777777777777777777777777777777"));
	}).then([each_once](std::vector<std::size_t> order) {
		assert(each_once(order));

		return set_selection("\"weighted\"");
	}).then([](std::string reason) {
		assert(reason.empty());
		return tried_order("address-weighted", Sha256::Hash("8888888888888888888888888888888888888888888888888888888888888888"));
	}).then([each_once](std::vector<std::size_t> order) {
		assert(each_once(order));
		return Ev::lift();
	});
}

/* `clboss-swap-max-provider-fee-ppm` left alone limits a swap to
 * 20000 ppm.  lightningd hands back the default it was given in the
 * manifest, so that one and the one SwapManager starts with must be
 * the same.  Runs before any test that sets the option.  */
Ev::Io<void> test_default_max_fee() {
	auto const amount = Ln::Amount::btc(0.01);
	Uuid within = Uuid::random();
	auto manifested = std::make_shared<std::string>();

	return Ev::lift().then([manifested]() {
		bus.subscribe<Boss::Msg::ManifestOption
			     >([manifested](Boss::Msg::ManifestOption const& o) {
			if (o.name == "clboss-swap-max-provider-fee-ppm")
				*manifested = o.default_value.output();
			return Ev::lift();
		});
		return bus.raise(Boss::Msg::Manifestation{});
	}).then([amount, within, manifested]() {
		assert(*manifested == "20000");

		swapsetups.accepted.clear();
		addresses.add("address-default");
		quotations.add({ Ln::Amount::sat(20001)
			       , Ln::Amount::sat(20000)
			       });
		/* Only the one at the limit may be tried.  */
		swapsetups.add({ "address-default", true, "invoice-default"
			       , Sha256::Hash("0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d")
			       , 30000
			       });
		return requester.start_swap(within, amount, amount);
	}).then([]() {
		return wait();
	}).then([within]() {
		assert(quotations.empty());
		assert(swapsetups.okay());
		assert(swapsetups.accepted.size() == 1);
		assert(swapsetups.accepted[0] == providers[1].get());
		assert(swapsetups.accepted_max_fee_ppm.back() == 20000);
		requester.expect_pending(within);
		return Ev::lift();
	});
}

/* `clboss-swap-max-provider-fee-ppm`.  A quotation is taken when its
 * fee is at most that many parts per million of the amount; when none
 * is, the swap fails rather than go to whoever asks least.  The swaps
 * here are of exactly 1000000 sat, so the limit in ppm is the fee in
 * sat.  */
Ev::Io<void> test_max_fee() {
	auto const amount = Ln::Amount::btc(0.01);
	Uuid within = Uuid::random();
	Uuid none = Uuid::random();
	Uuid unlimited = Uuid::random();

	return Ev::lift().then([]() {
		/* As at startup: a JSON number.  */
		return bus.raise(Boss::Msg::Option{
			"clboss-swap-max-provider-fee-ppm",
			Jsmn::Object::parse_json("{\"v\": 1000}")["v"],
			nullptr
		});
	}).then([amount, within]() {
		swapsetups.accepted.clear();
		warns_quotation_not_taken = 0;
		addresses.add("address-within");
		quotations.add({ Ln::Amount::sat(2000)
			       , Ln::Amount::sat(1000)
			       , Ln::Amount::sat(1001)
			       });
		/* Only the one at the limit may be tried.  */
		swapsetups.add({ "address-within", true, "invoice-within"
			       , Sha256::Hash("9999999999999999999999999999999999999999999999999999999999999999")
			       , 30000
			       });
		return requester.start_swap(within, amount, amount);
	}).then([]() {
		return wait();
	}).then([amount, within, none]() {
		assert(quotations.empty());
		assert(swapsetups.okay());
		assert(swapsetups.accepted.size() == 1);
		assert(swapsetups.accepted[0] == providers[1].get());
		/* The provider is told the limit, to hold the swap
		 * it creates to it.  */
		assert(swapsetups.accepted_max_fee_ppm.back() == 1000);
		/* Each of the two above the limit is logged.  */
		assert(warns_quotation_not_taken == 2);
		requester.expect_pending(within);

		/* Every quotation above the limit: the swap cannot
		 * shrink, so it fails, and no provider is asked.  */
		swapsetups.accepted.clear();
		addresses.add("address-none");
		quotations.add({ Ln::Amount::sat(2000)
			       , Ln::Amount::sat(3000)
			       });
		return requester.start_swap(none, amount, amount);
	}).then([]() {
		return wait();
	}).then([none]() {
		assert(quotations.empty());
		assert(swapsetups.accepted.empty());
		requester.expect_finished(none, false);

		/* Not a number: refused, and the limit stays.  */
		auto reason = std::make_shared<std::string>();
		return bus.raise(Boss::Msg::Option{
			"clboss-swap-max-provider-fee-ppm",
			Jsmn::Object::parse_json("\"1%\""),
			reason
		}).then([reason]() {
			assert(!reason->empty());
			return Ev::lift();
		});
	}).then([]() {
		/* As from setconfig: a string.  Negative lifts it.  */
		auto reason = std::make_shared<std::string>();
		return bus.raise(Boss::Msg::Option{
			"clboss-swap-max-provider-fee-ppm",
			Jsmn::Object::parse_json("\"-1\""),
			reason
		}).then([reason]() {
			assert(reason->empty());
			return Ev::lift();
		});
	}).then([amount, unlimited]() {
		/* The address of the failed swap was never paid to,
		 * and is used again.  */
		swapsetups.accepted.clear();
		quotations.add({Ln::Amount::sat(3000)});
		swapsetups.add({ "address-none", true, "invoice-unlimited"
			       , Sha256::Hash("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")
			       , 30000
			       });
		return requester.start_swap(unlimited, amount, amount);
	}).then([]() {
		return wait();
	}).then([unlimited]() {
		assert(swapsetups.okay());
		assert(swapsetups.accepted.size() == 1);
		requester.expect_pending(unlimited);
		return Ev::lift();
	});
}

/* An answer to a request the watchdog gave up on, landing while the
 * request that replaced it is in flight, belongs to no swap (#383).
 * Two swaps queue for addresses; the first one's request hangs, the
 * watchdog asks again, and the old answer arrives before the new one.
 * The swap setups fail the test if a swap's address is not the one
 * its own request got.  */
Ev::Io<void> test_late_newaddr() {
	auto const hash_first = Sha256::Hash("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
	auto const hash_second = Sha256::Hash("cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc");
	Uuid first = Uuid::random();
	Uuid second = Uuid::random();

	return Ev::lift().then([first]() {
		swapper.set_stall_timeout_secs(0.0);
		addresses.clear_held();
		/* The first swap's request hangs.  */
		addresses.hold_next();
		return requester.start_swap( first
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([second]() {
		/* The second one waits behind it.  */
		return requester.start_swap( second
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([]() {
		/* The watchdog asks again for the first swap.  That
		 * request is held as well, so that the old answer
		 * lands while it is in flight.  */
		addresses.hold_next();
		return bus.raise(Boss::Msg::Timer10Minutes{});
	}).then([]() {
		return wait();
	}).then([hash_first, hash_second]() {
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-first", true, "invoice-first"
			       , hash_first, 30000
			       });
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.add({ "address-second", true, "invoice-second"
			       , hash_second, 30000
			       });
		addresses.add("address-second");
		/* The answer to the abandoned request.  */
		return addresses.answer_held(0, "address-late");
	}).then([]() {
		return wait();
	}).then([]() {
		/* The answer to the current one.  */
		return addresses.answer_held(1, "address-first");
	}).then([]() {
		return wait();
	}).then([first, second]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		requester.expect_pending(first);
		requester.expect_pending(second);
		return onchain.listfunds({ { "address-first"
					   , Ln::Amount::sat(12100)
					   }
					 , { "address-second"
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([]() {
		return wait();
	}).then([first, second]() {
		requester.expect_finished(first, true);
		requester.expect_finished(second, true);
		addresses.clear_held();
		return Ev::lift();
	});
}

/* The same for a swap setup: the watchdog gives up on the provider's
 * answer and accepts a quotation again, and the old answer arrives
 * first.  A late swap must not be paid or recorded, and a late
 * failure must not drop the current round's quotation.  The swap is
 * paid and completed under the current round's swap.  */
Ev::Io<void> test_late_swap_creation(bool late_success) {
	auto const address = std::string(late_success ? "address-late-ok"
						       : "address-late-fail"
					);
	auto const hash_late = Sha256::Hash(late_success
		? "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
		: "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"
	);
	auto const hash_now = Sha256::Hash(late_success
		? "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"
		: "abababababababababababababababababababababababababababababababab"
	);
	auto const invoice_now = address + "-invoice";
	Uuid uuid = Uuid::random();

	return Ev::lift().then([uuid, address]() {
		swapper.set_stall_timeout_secs(0.0);
		swapsetups.clear_held();
		addresses.add(address);
		quotations.add({Ln::Amount::sat(100)});
		/* The provider's answer hangs.  */
		swapsetups.hold_next();
		return requester.start_swap( uuid
					   , Ln::Amount::btc(0.001)
					   , Ln::Amount::btc(0.012)
					   );
	}).then([]() {
		return wait();
	}).then([]() {
		/* The watchdog solicits and accepts again; that request
		 * is held as well.  */
		quotations.add({Ln::Amount::sat(100)});
		swapsetups.hold_next();
		return bus.raise(Boss::Msg::Timer10Minutes{});
	}).then([]() {
		return wait();
	}).then([address, hash_late, late_success]() {
		/* The answer to the abandoned request: never paid.  */
		return swapsetups.answer_held( 0
					     , { address, late_success
					       , late_success ? "invoice-late"
							      : ""
					       , hash_late, 30000
					       }
					     , false
					     );
	}).then([]() {
		return wait();
	}).then([address, hash_now, invoice_now]() {
		/* The answer to the current one: paid.  */
		return swapsetups.answer_held( 1
					     , { address, true, invoice_now
					       , hash_now, 30000
					       }
					     , true
					     );
	}).then([]() {
		return wait();
	}).then([uuid, address]() {
		assert(addresses.empty());
		assert(quotations.empty());
		assert(swapsetups.okay());
		requester.expect_pending(uuid);
		return onchain.listfunds({ { address
					   , Ln::Amount::sat(12100)
					   }
					 });
	}).then([]() {
		return wait();
	}).then([uuid]() {
		requester.expect_finished(uuid, true);
		swapsetups.clear_held();
		return Ev::lift();
	});
}

}

/*-----------------------------------------------------------------------------
Setup
-----------------------------------------------------------------------------*/

int main() {
	auto code = Ev::lift().then([&]() {
		return bus.raise(Boss::Msg::DbResource{db});
	}).then([&]() {
		return test_simple();
	}).then([&]() {
		return test_stall_recovery();
	}).then([&]() {
		return test_timeout_after_payment();
	}).then([&]() {
		return test_timeout_after_reveal();
	}).then([&]() {
		return test_selection();
	}).then([&]() {
		return test_default_max_fee();
	}).then([&]() {
		return test_max_fee();
	}).then([&]() {
		return test_late_newaddr();
	}).then([&]() {
		return test_late_swap_creation(true);
	}).then([&]() {
		return test_late_swap_creation(false);
	}).then([&]() {
		return Ev::lift(0);
	});

	return Ev::start(code);
}
