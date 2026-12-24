#pragma once

#include "nagram/ngs/json.h"

#include <QtCore/QByteArray>

namespace Nagram::Ngs {

inline constexpr qsizetype kPackageMagicSize = 4;
inline constexpr qsizetype kPackageIvSize = 12;
inline constexpr qsizetype kPackageTagSize = 16;
inline constexpr qsizetype kPackageKeySize = 32;
inline constexpr qsizetype kPackageMinSize =
	kPackageMagicSize + kPackageIvSize + kPackageTagSize;
inline constexpr qsizetype kMaxPlainSize = 16 * 1024 * 1024;
inline constexpr int kPbkdf2Iterations = 120000;
inline constexpr int kMinPasswordLength = 8;

// "NGS1"; also the AES-GCM AAD.
[[nodiscard]] QByteArray PackageMagic();

// PBKDF2-HMAC-SHA256(password UTF-8, "nagram-sync:" + userId, 120000, 32).
[[nodiscard]] QByteArray DeriveKey(const QString &password, qint64 userId);

enum class PackageError {
	None,
	InvalidKey,
	InvalidIv,
	RandomFailed,
	NotAPackage,
	DecryptFailed,
	DeflateFailed,
	InflateFailed,
	PlainTooLarge,
	JsonInvalid,
};

[[nodiscard]] QString PackageErrorText(PackageError error);

struct PackageBytesResult {
	QByteArray bytes;
	PackageError error = PackageError::None;

	[[nodiscard]] bool Ok() const {
		return (error == PackageError::None);
	}
};

struct PackagePlainResult {
	QByteArray plain;
	PackageError error = PackageError::None;

	[[nodiscard]] bool Ok() const {
		return (error == PackageError::None);
	}
};

struct SettingsEncodedResult {
	QByteArray package;
	PackageError error = PackageError::None;
	QString detail;

	[[nodiscard]] bool Ok() const {
		return (error == PackageError::None);
	}
};

struct SettingsDecodedResult {
	Json document;
	PackageError error = PackageError::None;
	QString detail;

	[[nodiscard]] bool Ok() const {
		return (error == PackageError::None);
	}
};

// Plaintext is gzip-compressed UTF-8 JSON, encrypted with AES-256-GCM
// (16-byte tag appended). Layout: "NGS1" | 12-byte IV | ciphertext | tag.
// A non-empty iv must be exactly 12 bytes (tests/cross-vectors only).
[[nodiscard]] PackageBytesResult EncodePackage(
	const QByteArray &key,
	const QByteArray &plain,
	const QByteArray &iv = {});

[[nodiscard]] PackagePlainResult DecodePackage(
	const QByteArray &key,
	const QByteArray &package);

[[nodiscard]] SettingsEncodedResult EncodeSettingsPackage(
	const QByteArray &key,
	const Json &settings,
	const QByteArray &iv = {});

[[nodiscard]] SettingsDecodedResult DecodeSettingsPackage(
	const QByteArray &key,
	const QByteArray &package);

} // namespace Nagram::Ngs
