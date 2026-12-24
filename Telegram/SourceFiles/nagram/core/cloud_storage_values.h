#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Nagram {

struct CloudStorageValue {
	enum class State {
		Missing, // key is absent from getStorageValues response
		String, // key is present with a string value
		Invalid, // key is present with a non-string value
	};

	State state = State::Missing;
	QString value;
};

using CloudStorageValues = QHash<QString, CloudStorageValue>;

// Parses the JSON object returned by getStorageValues while preserving the
// distinction between an absent key and a present non-string value.
[[nodiscard]] bool ParseCloudStorageValues(
	const QByteArray &json,
	const QStringList &keys,
	CloudStorageValues &out);

} // namespace Nagram
