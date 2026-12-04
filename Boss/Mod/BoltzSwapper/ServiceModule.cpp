#include"Boltz/Service.hpp"
#include"Boltz/SwapInfo.hpp"
#include"Boltz/SwapStatus.hpp"
#include"Boss/Mod/BoltzSwapper/ServiceModule.hpp"
#include"Boss/Msg/AcceptSwapQuotation.hpp"
#include"Boss/Msg/Block.hpp"
#include"Boss/Msg/ProvideSwapQuotation.hpp"
#include"Boss/Msg/SolicitSwapQuotation.hpp"
#include"Boss/Msg/SwapCreation.hpp"
#include"Boss/log.hpp"
#include"Ev/Io.hpp"
#include"S/Bus.hpp"
#include"Util/make_unique.hpp"

namespace Boss { namespace Mod { namespace BoltzSwapper {

class ServiceModule::Impl {
private:
	S::Bus& bus;
	std::unique_ptr<Boltz::Service> service;
	std::string raw_label;
	std::string label;
	bool quoting;

	std::unique_ptr<std::uint32_t> blockheight;

	void start() {
		bus.subscribe<Msg::Block
			     >([this](Msg::Block const& b) {
			if (!blockheight)
				blockheight = Util::make_unique<std::uint32_t
							       >();
			*blockheight = b.height;
			return service->on_block(*blockheight);
		});

		bus.subscribe<Msg::SolicitSwapQuotation
			     >([this](Msg::SolicitSwapQuotation const& q) {
			if (!quoting || !blockheight)
				return Ev::lift();

			auto solicitor = q.solicitor;
			auto amt = q.offchain_amount;
			auto round = q.round;

			return Ev::lift().then([this, amt]() {
				return service->get_quotation(amt);
			}).then([ this
				, solicitor
				, round
				](std::unique_ptr<Ln::Amount> fee) {
				if (!fee)
					return Ev::lift();

				return bus.raise(Msg::ProvideSwapQuotation{
					*fee, solicitor, this,
					label, round
				});
			});
		});

		bus.subscribe<Msg::AcceptSwapQuotation
			     >([this](Msg::AcceptSwapQuotation const& q) {
			/* If not talking to us, ignore.  */
			if (q.provider != this)
				return Ev::lift();

			if (!blockheight) {
				/* Should not happen.  Just fail it.  */
				return bus.raise(Msg::SwapCreation{
					false,
					"", Sha256::Hash(), 0,
					q.solicitor, this, q.round
				});
			}

			auto amt = q.offchain_amount;
			auto addr = q.onchain_address;
			auto solicitor = q.solicitor;
			auto round = q.round;
			auto max_fee_ppm = q.max_fee_ppm;
			return Ev::lift().then([this, amt, addr, max_fee_ppm]() {
				return service->swap( amt, addr, *blockheight
						    , max_fee_ppm
						    );
			}).then([this, solicitor, round
				](Boltz::SwapInfo res) {
				auto& invoice = res.invoice;
				auto timeout = res.timeout;
				auto& hash = res.hash;
				auto success = (invoice != "");

				return bus.raise(Msg::SwapCreation{
					success,
					std::move(invoice),
					std::move(hash),
					timeout,
					solicitor, this, round
				});
			});
		});
	}

public:
	Impl() =delete;
	explicit
	Impl( S::Bus& bus_
	    , std::unique_ptr<Boltz::Service> service_
	    , std::string label_
	    , bool quoting_
	    ) : bus(bus_)
	      , service(std::move(service_))
	      , raw_label(label_)
	      , label(std::string("Boltz::Service(\"") + label_ + "\")")
	      , quoting(quoting_)
	      { start(); }

	void set_quoting(bool quoting_) { quoting = quoting_; }
	std::string const& get_label() const { return raw_label; }
	std::uint32_t get_blockheight() const {
		return blockheight ? *blockheight : 0;
	}
	Ev::Io<std::vector<Boltz::SwapStatus>> list_swaps() {
		return service->list_swaps();
	}
};

void ServiceModule::set_quoting(bool quoting) {
	pimpl->set_quoting(quoting);
}
std::string const& ServiceModule::label() const {
	return pimpl->get_label();
}
std::uint32_t ServiceModule::blockheight() const {
	return pimpl->get_blockheight();
}
Ev::Io<std::vector<Boltz::SwapStatus>> ServiceModule::list_swaps() {
	return pimpl->list_swaps();
}

ServiceModule::ServiceModule(ServiceModule&&) =default;
ServiceModule& ServiceModule::operator=(ServiceModule&&) =default;
ServiceModule::~ServiceModule() =default;

ServiceModule::ServiceModule
	( S::Bus& bus
	, std::unique_ptr<Boltz::Service> service
	, std::string label
	, bool quoting
	) : pimpl(Util::make_unique<Impl>( bus
					 , std::move(service)
					 , std::move(label)
					 , quoting
					 ))
	  { }

}}}
