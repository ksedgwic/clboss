#include"Boss/Mod/BoltzSwapper/Env.hpp"
#include"Boss/Mod/BoltzSwapper/Main.hpp"
#include"Boss/Mod/BoltzSwapper/ServiceCreator.hpp"
#include"Util/make_unique.hpp"

namespace {

    auto const boltz_instances = std::map< Boss::Msg::Network, std::vector<Boss::Mod::BoltzSwapper::Instance> >
    {
        { Boss::Msg::Network_Bitcoin,
    /* Historically, the clearnet API endpoint was used as the in-database label
     * for Boltz services.
     * The boltz.exchange service thus uses the API endpoint as the label for
     * back-compatibility.
     * Other services since then were added after we had a separate label.
     * The URLs are API roots: the service appends the /v2/... paths.
     */
      {
          { "https://boltz.exchange/api",
          "https://api.boltz.exchange",
          "http://boltzzzbnus4m7mta3cxmflnps4fp7dueu2tgurstbvrbt6xswzcocyd.onion/api"
          },
          { "AutonomousOrganization@github.com",
              "",
              "http://jsyqqszgfrya6nj7nhi4hu4tdpuvfursl7dyxeiukzit5mvckqbzxpad.onion"
            },
          /* SATS Routing serves the Boltz API v2 at the site root.  */
          { "satsrouting.exchange",
              "https://satsrouting.exchange",
              "http://w2mqd2fcbgiop7oyxoes2ozmdnvgon22oipj7vzh2rquepf7cxauauad.onion"
            },
          { "middle-way.space",
              "https://api.middle-way.space",
              "http://middlwayksj5gak7pgaag32kcslzkjrpois57qtquiydpaqpy5fhzhqd.onion"
            }
      }
    },
        { Boss::Msg::Network_Signet,
            {
              { "signet-boltz-backend-for-clboss",
                  "http://127.0.0.1:8080",
                  "http://boltz7ckqss7j66wjjqlm334qccsrjie552gdnvn6vwztnzk7bqwsdad.onion"
              }
          }
        },
        { Boss::Msg::Network_Testnet,
            {
              { "https://testnet.boltz.exchange/api",
                  "https://api.testnet.boltz.exchange",
                  "http://tboltzzrsoc3npe6sydcrh37mtnfhnbrilqi45nao6cgc6dr7n2eo3id.onion/api"
              }
          }
        }
    };

}

namespace Boss { namespace Mod { namespace BoltzSwapper {

    class Main::Impl {
    private:
        Env env;
        ServiceCreator creator;

    public:
        Impl(S::Bus& bus, Ev::ThreadPool& threadpool)
            : env(bus)
            , creator(bus, threadpool, env, boltz_instances)
        { }
    };

    Main::Main(Main&&) =default;
    Main& Main::operator=(Main&&) =default;
    Main::~Main() =default;

    Main::Main( S::Bus& bus
          , Ev::ThreadPool& threadpool
          ) : pimpl(Util::make_unique<Impl>(bus, threadpool))
    { }

}}}
