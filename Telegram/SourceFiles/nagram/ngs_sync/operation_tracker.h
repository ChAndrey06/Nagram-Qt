#pragma once

#include <memory>
#include <set>
#include <vector>

namespace Nagram::NgsSync {

// Shared state of one in-flight settings-sync operation. The state carries a
// cancelled flag so callbacks that captured it can observe cancellation.
struct OperationStateBase {
	bool cancelled = false;
	std::set<int> requests;
};

template <typename State>
class OperationTracker final {
public:
	using Ptr = std::shared_ptr<State>;

	[[nodiscard]] bool busy() const {
		return _busy;
	}

	[[nodiscard]] Ptr begin() {
		auto result = std::make_shared<State>();
		_current = result;
		_busy = true;
		return result;
	}

	[[nodiscard]] bool active(const Ptr &operation) const {
		return operation
			&& !operation->cancelled
			&& _current == operation;
	}

	[[nodiscard]] bool finish(const Ptr &operation) {
		if (!active(operation)) {
			return false;
		}
		_busy = false;
		_current.reset();
		return true;
	}

	[[nodiscard]] Ptr cancel() {
		auto result = std::move(_current);
		if (result) {
			result->cancelled = true;
		}
		_busy = false;
		return result;
	}

	void trackRequest(const Ptr &operation, int requestId) {
		if (operation && requestId && !operation->cancelled) {
			operation->requests.insert(requestId);
		}
	}

	void untrackRequest(const Ptr &operation, int requestId) {
		if (operation && requestId) {
			operation->requests.erase(requestId);
		}
	}

	[[nodiscard]] std::vector<int> cancelWithRequests() {
		const auto operation = cancel();
		if (!operation) {
			return {};
		}
		auto result = std::vector<int>(
			operation->requests.begin(),
			operation->requests.end());
		operation->requests.clear();
		return result;
	}

private:
	Ptr _current;
	bool _busy = false;
};

} // namespace Nagram::NgsSync
