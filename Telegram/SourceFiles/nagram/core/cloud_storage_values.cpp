#include "nagram/core/cloud_storage_values.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace Nagram {

bool ParseCloudStorageValues(
		const QByteArray &json,
		const QStringList &keys,
		CloudStorageValues &out) {
	const auto document = QJsonDocument::fromJson(json);
	if (!document.isObject()) {
		return false;
	}
	const auto object = document.object();
	out.clear();
	out.reserve(keys.size());
	for (const auto &key : keys) {
		const auto found = object.constFind(key);
		if (found == object.constEnd()) {
			out.insert(key, { CloudStorageValue::State::Missing, {} });
		} else if (!found->isString()) {
			out.insert(key, { CloudStorageValue::State::Invalid, {} });
		} else {
			out.insert(key, {
				CloudStorageValue::State::String,
				found->toString(),
			});
		}
	}
	return true;
}

} // namespace Nagram
