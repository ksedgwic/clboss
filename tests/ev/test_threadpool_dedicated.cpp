#undef NDEBUG
/* Blocking work that fills one ThreadPool must not hold up
 * work in another ThreadPool.  Boss::Main relies on this to
 * keep reading stdin while modules block in the shared pool.
 */
#include<assert.h>
#include<string>
#include<unistd.h>
#include"Ev/Io.hpp"
#include"Ev/ThreadPool.hpp"
#include"Ev/concurrent.hpp"
#include"Ev/start.hpp"

int main() {
	int pipes[2];
	auto pipe_res = pipe(pipes);
	assert(pipe_res == 0);
	auto read_end = pipes[0];
	auto write_end = pipes[1];

	auto constexpr num_blocked = 2;
	auto shared = Ev::ThreadPool(num_blocked);
	auto dedicated = Ev::ThreadPool(1);

	auto blocked_done = 0;
	auto dedicated_done = false;

	/* Read one byte, blocking until it arrives.  */
	auto block = [&]() {
		return shared.background<int>([read_end]() {
			char c;
			auto res = ssize_t();
			do {
				res = read(read_end, &c, 1);
			} while (res < 0);
			return 0;
		}).then([&](int) {
			++blocked_done;
			return Ev::lift();
		});
	};

	auto code = Ev::lift();
	for (auto i = 0; i < num_blocked; ++i)
		code += Ev::concurrent(block());
	/* One more task waits behind the blocked ones.  */
	code += Ev::concurrent(block());
	code += dedicated.background<int>([]() {
		return 0;
	}).then([&](int) {
		dedicated_done = true;
		/* The shared pool is still blocked.  */
		assert(blocked_done == 0);
		/* Release the blocked tasks.  */
		auto buf = std::string(num_blocked + 1, 'x');
		auto res = write(write_end, buf.data(), buf.size());
		assert(res == ssize_t(buf.size()));
		return Ev::lift();
	});

	auto ec = Ev::start(std::move(code).then([]() {
		return Ev::lift(0);
	}));
	assert(ec == 0);
	assert(dedicated_done);
	assert(blocked_done == num_blocked + 1);

	close(read_end);
	close(write_end);
	return 0;
}
