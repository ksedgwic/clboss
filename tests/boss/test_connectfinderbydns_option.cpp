#undef NDEBUG
#include"Boss/Mod/ConnectFinderByDns.hpp"
#include"Boss/Msg/JsonCout.hpp"
#include"Boss/Msg/ManifestOption.hpp"
#include"Boss/Msg/Manifestation.hpp"
#include"Boss/Msg/Network.hpp"
#include"Boss/Msg/Option.hpp"
#include"Ev/Io.hpp"
#include"Ev/start.hpp"
#include"Jsmn/Object.hpp"
#include"Json/Out.hpp"
#include"S/Bus.hpp"
#include<algorithm>
#include<assert.h>
#include<sstream>
#include<string>
#include<utility>
#include<vector>

/* clboss-dns-seed is registered as a repeatable string option
 * with no default; each valid hostname it carries is added to
 * the seed list after the built-in seeds, through every
 * resolver; a value that is not a hostname is refused.  The
 * option values are observed through the log line each one
 * writes, and the resulting list through
 * ConnectFinderByDns_seeds.  */

namespace {

typedef std::vector<std::pair<std::string, std::string>> Entries;

bool has(Entries const& es, char const* resolver, char const* seed) {
	return std::find( es.begin(), es.end()
			, std::make_pair( std::string(resolver)
					, std::string(seed)
					)
			) != es.end();
}

}

int main() {
	using Boss::Mod::ConnectFinderByDns_seeds;

	/* Mainnet has built-in seeds, through both resolvers.  */
	auto main = ConnectFinderByDns_seeds( Boss::Msg::Network_Bitcoin
					    , {}
					    );
	assert(main.size() == 2);
	assert(has(main, "1.1.1.1", "nodes.lightning.wiki"));
	assert(has(main, "8.8.8.8", "nodes.lightning.wiki"));

	/* Other networks have none.  */
	assert(ConnectFinderByDns_seeds(Boss::Msg::Network_Signet, {})
	       .empty());

	/* Operator seeds come after the built-in ones, on any
	 * network, and repeats (also in the prefixed form) are
	 * dropped.  */
	auto ext = ConnectFinderByDns_seeds( Boss::Msg::Network_Bitcoin
					   , { "seed.example.com"
					     , "_nodes._tcp.nodes.lightning.wiki"
					     , "_nodes._tcp.seed.example.com"
					     , "other.example.org"
					     }
					   );
	assert(ext.size() == 6);
	assert(ext[0].second == "nodes.lightning.wiki");
	assert(ext[1].second == "nodes.lightning.wiki");
	assert(has(ext, "1.1.1.1", "seed.example.com"));
	assert(has(ext, "8.8.8.8", "seed.example.com"));
	assert(has(ext, "1.1.1.1", "other.example.org"));
	assert(has(ext, "8.8.8.8", "other.example.org"));
	auto sig = ConnectFinderByDns_seeds( Boss::Msg::Network_Signet
					   , {"signet.example.com"}
					   );
	assert(sig.size() == 2);
	assert(has(sig, "1.1.1.1", "signet.example.com"));

	/* The module: manifest and option parsing.  No Msg::Begin
	 * is raised, so it never runs `dig`.  */
	auto bus = S::Bus();
	auto mut = Boss::Mod::ConnectFinderByDns(bus);

	auto manifested = std::vector<Boss::Msg::ManifestOption>();
	bus.subscribe<Boss::Msg::ManifestOption
		     >([&](Boss::Msg::ManifestOption const& o) {
		manifested.push_back(o);
		return Ev::lift();
	});
	auto logs = std::vector<std::string>();
	bus.subscribe<Boss::Msg::JsonCout
		     >([&](Boss::Msg::JsonCout const& m) {
		auto is = std::istringstream(m.obj.output());
		auto js = Jsmn::Object();
		is >> js;
		if ( js.is_object() && js.has("method")
		  && std::string(js["method"]) == "log"
		   )
			logs.push_back(std::string(js["params"]["message"]));
		return Ev::lift();
	});
	auto logged = [&](char const* needle) {
		return std::any_of( logs.begin(), logs.end()
				  , [&](std::string const& l) {
			return l.find(needle) != std::string::npos;
		});
	};

	auto code = Ev::lift().then([&]() {
		return bus.raise(Boss::Msg::Manifestation{});
	}).then([&]() {
		assert(manifested.size() == 1);
		auto const& o = manifested[0];
		assert(o.name == "clboss-dns-seed");
		assert(o.type == Boss::Msg::OptionType_String);
		assert(o.multi);
		assert(!o.dynamic);
		/* lightningd would pass a non-null default as an
		 * entry when the option is never given.  */
		assert(o.default_value.output() == "null");

		/* Another module's option is not ours.  */
		return bus.raise(Boss::Msg::Option{
			"clboss-min-channel",
			Jsmn::Object::parse_json("{\"v\": \"seed.example.com\"}")["v"],
			nullptr
		});
	}).then([&]() {
		assert(logs.empty());

		/* lightningd passes a multi option as an array.  */
		return bus.raise(Boss::Msg::Option{
			"clboss-dns-seed",
			Jsmn::Object::parse_json(
				"[\"seed.example.com\", \"+tcp\", 5, "
				"\"other.example.org\"]"
			),
			nullptr
		});
	}).then([&]() {
		assert(logs.size() == 4);
		assert(logged("Adding seed seed.example.com."));
		assert(logged("Adding seed other.example.org."));
		assert(logged("Ignoring clboss-dns-seed=\"+tcp\""));
		assert(logged("Ignoring clboss-dns-seed=5"));

		/* A lone string is accepted too.  */
		return bus.raise(Boss::Msg::Option{
			"clboss-dns-seed",
			Jsmn::Object::parse_json("{\"v\": \"third.example.net\"}")["v"],
			nullptr
		});
	}).then([&]() {
		assert(logs.size() == 5);
		assert(logged("Adding seed third.example.net."));
		return Ev::lift(0);
	});

	return Ev::start(code);
}
