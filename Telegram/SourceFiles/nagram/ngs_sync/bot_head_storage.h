#pragma once

#include "nagram/core/cloud_storage_values.h"
#include "nagram/ngs/transport.h"

#include <QtCore/QString>

namespace Nagram::NgsSync {

struct StoredBotHeadProbe {
	Ngs::StoredBotHead status = Ngs::StoredBotHead::Missing;
	QString value;
};

// Storage adapter always inserts an entry for every requested key, including
// State::Missing. A missing entry is a fresh destination, not corruption.
[[nodiscard]] inline StoredBotHeadProbe ProbeStoredBotHead(
		const CloudStorageValues &values) {
	const auto key = Ngs::BotHeadKey();
	const auto it = values.constFind(key);
	if (it == values.constEnd()
		|| it->state == CloudStorageValue::State::Missing) {
		return { Ngs::StoredBotHead::Missing, {} };
	}
	const auto isString = (it->state == CloudStorageValue::State::String);
	const auto status = Ngs::ClassifyStoredBotHead(
		true,
		isString,
		isString ? it->value : QString());
	return {
		status,
		(status == Ngs::StoredBotHead::Valid) ? it->value : QString(),
	};
}

} // namespace Nagram::NgsSync
