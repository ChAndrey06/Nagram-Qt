#include "nagram/ngs/settings.h"

#include "nagram/ngs/folders.h"

#include <QtCore/QCryptographicHash>

namespace Nagram::Ngs {
namespace {

bool IsScalarValue(const Json &value) {
	return value.IsString() || value.IsNumber() || value.IsBool();
}

} // namespace

QString SettingsFormatKey() {
	return QStringLiteral("nagram_sync_format");
}

QString SettingsFoldersKey() {
	return QStringLiteral("nagram_folders_account");
}

QString SettingsSecureKey() {
	return QStringLiteral("nagram_secure");
}

bool IsAllowedSettingsSection(const QString &name) {
	return (name == QStringLiteral("nkmrcfg"))
		|| (name == QStringLiteral("nekodialogconfig"))
		|| (name == QStringLiteral("mainconfig"))
		|| (name == QStringLiteral("userconfing"))
		|| (name == QStringLiteral("themeconfig"));
}

bool IsFullSnapshotSection(const QString &name) {
	return (name == QStringLiteral("nkmrcfg"))
		|| (name == QStringLiteral("nekodialogconfig"));
}

bool IsProtectedLocalNkmrcfgKey(const QString &name) {
	return (name == QStringLiteral("ExtendedFeatureUnlockedToken"))
		|| (name == QStringLiteral("ShowHiddenFeature"));
}

QString SettingsErrorText(SettingsError error) {
	switch (error) {
	case SettingsError::None: return QStringLiteral("ok");
	case SettingsError::NotObject: return QStringLiteral("settings must be a JSON object");
	case SettingsError::UnsupportedFormat: return QStringLiteral("unsupported package format");
	case SettingsError::BadSection: return QStringLiteral("section is not a JSON object");
	case SettingsError::UnknownSection: return QStringLiteral("unknown section");
	case SettingsError::BadValue: return QStringLiteral("section value is not a scalar");
	case SettingsError::BadFolders: return QStringLiteral("bad or missing folders snapshot");
	}
	return QStringLiteral("unknown error");
}

SettingsValidation ValidateSettings(const Json &settings) {
	if (!settings.IsObject()) {
		return { SettingsError::NotObject, QString() };
	}
	const auto *format = settings.Find(SettingsFormatKey());
	const auto formatValue = format ? format->TryInt32() : std::nullopt;
	if (!formatValue || *formatValue != kSettingsFormatVersion) {
		return {
			SettingsError::UnsupportedFormat,
			formatValue
				? QStringLiteral("format %1").arg(*formatValue)
				: QStringLiteral("missing format"),
		};
	}
	const auto formatKey = SettingsFormatKey();
	const auto foldersKey = SettingsFoldersKey();
	const auto secureKey = SettingsSecureKey();
	for (const auto &member : settings.AsObject()) {
		const auto &name = member.first;
		const auto &value = member.second;
		if (name == formatKey) {
			continue;
		} else if (name == foldersKey) {
			if (value.IsNull()) {
				continue;
			} else if (!value.IsString()) {
				return {
					SettingsError::BadFolders,
					QStringLiteral("folder snapshot must be a string or null"),
				};
			}
			QString parseError;
			if (!FolderSnapshot::Parse(
					value.AsString().toUtf8(),
					&parseError)) {
				return {
					SettingsError::BadFolders,
					parseError,
				};
			}
			continue;
		}
		if (!value.IsObject()) {
			return {
				SettingsError::BadSection,
				name,
			};
		}
		if (name != secureKey && !IsAllowedSettingsSection(name)) {
			return {
				SettingsError::UnknownSection,
				name,
			};
		}
		for (const auto &item : value.AsObject()) {
			if (!IsScalarValue(item.second)) {
				return {
					SettingsError::BadValue,
					name + QLatin1Char('.') + item.first,
				};
			}
		}
	}
	return {};
}

QString ContentHash(const Json &settings) {
	const auto canonical = settings.Canonical().toUtf8();
	return QString::fromLatin1(
		QCryptographicHash::hash(canonical, QCryptographicHash::Sha256)
			.toHex());
}

QString ShortHash(const QString &fullHash) {
	return fullHash.left(16);
}

bool ShouldUpload(bool force, const QString &hash, const QString &lastHash) {
	return force || (hash != lastHash);
}

UploadMergeResult MergeForUpload(
		const std::optional<Json> &baseline,
		const DesktopChanges &changes) {
	auto result = UploadMergeResult();
	if (baseline) {
		const auto validation = ValidateSettings(*baseline);
		if (!validation.Ok()) {
			result.error = validation.error;
			result.detail = validation.detail;
			return result;
		}
		result.settings = *baseline;
	} else {
		result.settings = Json::MakeObject();
	}
	for (const auto &key : changes.nkmrcfg) {
		if (!IsScalarValue(key.second)) {
			result.error = SettingsError::BadValue;
			result.detail = QStringLiteral("nkmrcfg.") + key.first;
			return result;
		}
	}
	result.settings.Insert(
		SettingsFormatKey(),
		Json::MakeInt(kSettingsFormatVersion));

	// Existing baseline keys stay in place; nkmrcfg is only created when
	// desktop actually owns keys to put in it.
	if (!changes.nkmrcfg.isEmpty()) {
		auto existing = result.settings.Find(QStringLiteral("nkmrcfg"));
		if (existing && !existing->IsObject()) {
			result.error = SettingsError::BadSection;
			result.detail = QStringLiteral("nkmrcfg");
			return result;
		}
		if (!existing) {
			result.settings.Insert(
				QStringLiteral("nkmrcfg"),
				Json::MakeObject());
			existing = result.settings.Find(QStringLiteral("nkmrcfg"));
		}
		for (const auto &key : changes.nkmrcfg) {
			existing->Insert(key.first, key.second);
		}
	}

	const auto foldersKey = SettingsFoldersKey();
	switch (changes.folders) {
	case DesktopChanges::FolderAction::Keep:
		break;
	case DesktopChanges::FolderAction::SetNull:
		result.settings.Insert(foldersKey, Json::MakeNull());
		break;
	case DesktopChanges::FolderAction::SetSnapshot: {
		QString parseError;
		if (!FolderSnapshot::Parse(
				changes.folderSnapshot.toUtf8(),
				&parseError)) {
			result.error = SettingsError::BadFolders;
			result.detail = parseError;
			result.settings = Json();
			return result;
		}
		result.settings.Insert(
			foldersKey,
			Json::MakeString(changes.folderSnapshot));
		break;
	}
	}

	const auto validation = ValidateSettings(result.settings);
	if (!validation.Ok()) {
		result.error = validation.error;
		result.detail = validation.detail;
		result.settings = Json();
	}
	return result;
}

} // namespace Nagram::Ngs
