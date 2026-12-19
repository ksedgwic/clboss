#undef NDEBUG
#include"DnsSeed/get.hpp"
#include<assert.h>

int main() {
	/* A bare seed gets the BOLT 10 prefix.  */
	assert( DnsSeed::query_name("nodes.lightning.wiki")
	     == "_nodes._tcp.nodes.lightning.wiki"
	      );
	/* A seed already in that form is unchanged.  */
	assert( DnsSeed::query_name("_nodes._tcp.nodes.lightning.wiki")
	     == "_nodes._tcp.nodes.lightning.wiki"
	      );
	/* Only a leading prefix counts.  */
	assert( DnsSeed::query_name("seed._nodes._tcp.example.com")
	     == "_nodes._tcp.seed._nodes._tcp.example.com"
	      );

	assert(DnsSeed::valid_seed_name("nodes.lightning.wiki"));
	assert(DnsSeed::valid_seed_name("_nodes._tcp.nodes.lightning.wiki"));
	assert(DnsSeed::valid_seed_name("Seed-1.Example.COM"));
	assert(DnsSeed::valid_seed_name("localhost"));

	assert(!DnsSeed::valid_seed_name(""));
	/* Would be read as dig options.  */
	assert(!DnsSeed::valid_seed_name("+tcp"));
	assert(!DnsSeed::valid_seed_name("-f/etc/passwd"));
	assert(!DnsSeed::valid_seed_name("seed.-x.com"));
	/* Empty labels.  */
	assert(!DnsSeed::valid_seed_name("."));
	assert(!DnsSeed::valid_seed_name("seed..com"));
	assert(!DnsSeed::valid_seed_name(".seed.com"));
	assert(!DnsSeed::valid_seed_name("seed.com."));
	/* Other characters.  */
	assert(!DnsSeed::valid_seed_name("seed.com SRV"));
	assert(!DnsSeed::valid_seed_name("@1.1.1.1"));
	assert(!DnsSeed::valid_seed_name("seed.com:53"));
	assert(!DnsSeed::valid_seed_name(std::string(254, 'a')));

	return 0;
}
