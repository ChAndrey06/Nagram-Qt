#pragma once

#include "nagram/ngs/json.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <optional>

namespace Nagram::Ngs {

inline constexpr qint32 kSettingsFormatVersion = 1;

[[nodiscard]] QString SettingsFormatKey(); // nagram_sync_format
[[nodiscard]] QString SettingsFoldersKey(); // nagram_folders_account
[[nodiscard]] QString SettingsSecureKey(); // nagram_secure

// ALLOWED sections of SettingsSync.validate().
[[nodiscard]] bool IsAllowedSettingsSection(const QString &name);
// FULL_SNAPSHOTS: nkmrcfg, nekodialogconfig.
[[nodiscard]] bool IsFullSnapshotSection(const QString &name);
// Keys never removed from Android's local nkmrcfg on import.
[[nodiscard]] bool IsProtectedLocalNkmrcfgKey(const QString &name);

enum class SettingsError {
	None,
	NotObject,
	UnsupportedFormat,
	BadSection,
	UnknownSection,
	BadValue,
	BadFolders,
};

[[nodiscard]] QString SettingsErrorText(SettingsError error);

struct SettingsValidation {
	SettingsError error = SettingsError::None;
	QString detail;

	[[nodiscard]] bool Ok() const {
		return (error == SettingsError::None);
	}
};

// SettingsSync.validate(): format must coerce to 1; only known sections (plus
// nagram_secure); each section is an object of scalar string/number/bool
// values; nagram_folders_account is null or a string that parses as a JSON
// object; unknown top-level keys reject the package.
[[nodiscard]] SettingsValidation ValidateSettings(const Json &settings);

// SettingsSync.hash(): SHA-256 hex (lowercase) of the canonical JSON quirk.
[[nodiscard]] QString ContentHash(const Json &settings);

// First 16 hex chars, as put in captions and bot metadata.
[[nodiscard]] QString ShortHash(const QString &fullHash);

// Android upload skips when !force && hash == lastHash.
[[nodiscard]] bool ShouldUpload(
	bool force,
	const QString &hash,
	const QString &lastHash);

// What desktop wants to change when it uploads. Everything else comes from
// the baseline package (the newest downloaded package), if any.
struct DesktopChanges {
	// Scalar keys inside nkmrcfg owned by desktop; only these keys are added
	// or updated. Existing baseline keys are kept.
	QVector<QPair<QString, Json>> nkmrcfg;

	enum class FolderAction {
		Keep, // leave baseline nagram_folders_account as-is / omit if absent
		SetNull, // explicit null: removes Nagram folders on Android
		SetSnapshot, // replace with folderSnapshot (raw JSON object string)
	};
	FolderAction folders = FolderAction::Keep;
	QString folderSnapshot;
};

struct UploadMergeResult {
	Json settings;
	SettingsError error = SettingsError::None;
	QString detail;

	[[nodiscard]] bool Ok() const {
		return (error == SettingsError::None);
	}
};

// Builds the settings object for upload from an optional baseline package and
// desktop-owned changes, following the merge rules:
//  - baseline sections desktop does not own are preserved verbatim;
//  - sections absent from baseline are omitted unless desktop provides them
//    (never creates empty nkmrcfg/nekodialogconfig/etc.);
//  - only desktop-owned nkmrcfg keys are added/updated;
//  - folders are only changed when requested; snapshots must be JSON objects;
//  - nagram_sync_format is always integer 1;
//  - the result is validated with ValidateSettings().
[[nodiscard]] UploadMergeResult MergeForUpload(
	const std::optional<Json> &baseline,
	const DesktopChanges &changes);

} // namespace Nagram::Ngs
