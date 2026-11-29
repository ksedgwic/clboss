#ifndef BOSS_MOD_CONNECTFINDERBYDNS_HPP
#define BOSS_MOD_CONNECTFINDERBYDNS_HPP

#include"Boss/Msg/Network.hpp"
#include<memory>
#include<string>
#include<utility>
#include<vector>

namespace S { class Bus; }

namespace Boss { namespace Mod {

/** class Boss::Mod::ConnectFinderByDns
 *
 * @brief module to find new connection candidates
 * by referring to DNS seeds.
 */
class ConnectFinderByDns {
private:
	class Impl;
	std::unique_ptr<Impl> pimpl;

public:
	ConnectFinderByDns() =delete;
	explicit
	ConnectFinderByDns(S::Bus& bus);
	ConnectFinderByDns(ConnectFinderByDns&&);
	~ConnectFinderByDns();
};

/** Boss::Mod::ConnectFinderByDns_seeds
 *
 * @brief the (resolver, seed) pairs to query on the given
 * network: the built-in seeds for it, followed by each
 * operator seed (from `clboss-dns-seed`) through every
 * built-in resolver.  Duplicates are dropped, comparing seeds
 * by their query name, so `x` and `_nodes._tcp.x` are the
 * same seed.
 */
std::vector<std::pair<std::string, std::string>>
ConnectFinderByDns_seeds( Msg::Network network
			, std::vector<std::string> const& operator_seeds
			);

}}

#endif /* !defined(BOSS_MOD_CONNECTFINDERBYDNS_HPP) */
