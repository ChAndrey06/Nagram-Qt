#include "nagram/ngs/package.h"

#include <QtCore/QString>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <zlib.h>

#include <limits>
#include <vector>

namespace Nagram::Ngs {
namespace {

constexpr char kMagicBytes[kPackageMagicSize] = { 'N', 'G', 'S', '1' };

QByteArray GzipCompress(const QByteArray &plain, bool *ok) {
	*ok = false;
	z_stream stream{};
	if (deflateInit2(
			&stream,
			Z_DEFAULT_COMPRESSION,
			Z_DEFLATED,
			15 + 16,
			8,
			Z_DEFAULT_STRATEGY) != Z_OK) {
		return {};
	}
	QByteArray out;
	auto inputOffset = int(0);
	auto inputSize = plain.size();
	stream.next_in = reinterpret_cast<Bytef *>(
		const_cast<char *>(plain.constData()));
	stream.avail_in = 0;
	stream.next_out = nullptr;
	stream.avail_out = 0;
	unsigned char buffer[8192];
	auto finish = false;
	auto failed = false;
	while (true) {
		if (stream.avail_in == 0) {
			const auto remaining = inputSize - inputOffset;
			const auto chunk = std::min<qsizetype>(
				remaining,
				std::numeric_limits<uInt>::max());
			stream.next_in = reinterpret_cast<Bytef *>(
				const_cast<char *>(plain.constData()) + inputOffset);
			stream.avail_in = uInt(chunk);
			inputOffset += int(chunk);
		}
		const auto flush = (inputOffset >= inputSize)
			? Z_FINISH
			: Z_NO_FLUSH;
		while (true) {
			stream.next_out = buffer;
			stream.avail_out = sizeof(buffer);
			const auto result = deflate(&stream, flush);
			if (result == Z_STREAM_ERROR) {
				failed = true;
				break;
			}
			const auto produced = sizeof(buffer) - stream.avail_out;
			if (produced > 0) {
				out.append(reinterpret_cast<const char *>(buffer), int(produced));
			}
			if (result == Z_STREAM_END) {
				finish = true;
				break;
			} else if (stream.avail_out != 0) {
				break;
			}
		}
		if (failed || finish) {
			break;
		}
	}
	deflateEnd(&stream);
	if (failed || !finish) {
		return {};
	}
	*ok = true;
	return out;
}

QByteArray GzipDecompress(
		const QByteArray &compressed,
		qsizetype maxSize,
		PackageError *error) {
	*error = PackageError::None;
	z_stream stream{};
	if (inflateInit2(&stream, 15 + 16) != Z_OK) {
		*error = PackageError::InflateFailed;
		return {};
	}
	QByteArray out;
	auto offset = int(0);
	const auto inputSize = compressed.size();
	stream.next_in = nullptr;
	stream.avail_in = 0;
	unsigned char buffer[8192];
	auto done = false;
	auto failed = false;
	while (!done && !failed) {
		if (stream.avail_in == 0 && offset < inputSize) {
			const auto remaining = inputSize - offset;
			const auto chunk = std::min<qsizetype>(
				remaining,
				std::numeric_limits<uInt>::max());
			stream.next_in = reinterpret_cast<Bytef *>(
				const_cast<char *>(compressed.constData()) + offset);
			stream.avail_in = uInt(chunk);
			offset += int(chunk);
		}
		stream.next_out = buffer;
		stream.avail_out = sizeof(buffer);
		const auto result = inflate(&stream, Z_NO_FLUSH);
		const auto produced = sizeof(buffer) - stream.avail_out;
		if (produced > 0) {
			if (out.size() + qsizetype(produced) > maxSize) {
				*error = PackageError::PlainTooLarge;
				failed = true;
				break;
			}
			out.append(reinterpret_cast<const char *>(buffer), int(produced));
		}
		if (result == Z_STREAM_END) {
			if (stream.avail_in == 0 && offset >= inputSize) {
				done = true;
			} else if (inflateReset2(&stream, 15 + 16) != Z_OK) {
				*error = PackageError::InflateFailed;
				failed = true;
			}
		} else if (result == Z_OK) {
			// keep going
		} else if (result == Z_BUF_ERROR) {
			if (stream.avail_in == 0 && offset >= inputSize) {
				// truncated stream
				*error = PackageError::InflateFailed;
				failed = true;
			}
		} else {
			*error = PackageError::InflateFailed;
			failed = true;
		}
	}
	inflateEnd(&stream);
	if (failed) {
		return {};
	} else if (!done) {
		*error = PackageError::InflateFailed;
		return {};
	}
	return out;
}

} // namespace

QByteArray PackageMagic() {
	return QByteArray(kMagicBytes, kPackageMagicSize);
}

QByteArray DeriveKey(const QString &password, qint64 userId) {
	const auto passwordBytes = password.toUtf8();
	const auto salt = QByteArrayLiteral("nagram-sync:")
		+ QByteArray::number(userId);
	auto key = QByteArray(kPackageKeySize, Qt::Uninitialized);
	const auto ok = PKCS5_PBKDF2_HMAC(
		passwordBytes.constData(),
		passwordBytes.size(),
		reinterpret_cast<const unsigned char *>(salt.constData()),
		salt.size(),
		kPbkdf2Iterations,
		EVP_sha256(),
		key.size(),
		reinterpret_cast<unsigned char *>(key.data()));
	if (ok != 1) {
		return {};
	}
	return key;
}

QString PackageErrorText(PackageError error) {
	switch (error) {
	case PackageError::None: return QStringLiteral("ok");
	case PackageError::InvalidKey: return QStringLiteral("key must be 32 bytes");
	case PackageError::InvalidIv: return QStringLiteral("iv must be 12 bytes");
	case PackageError::RandomFailed: return QStringLiteral("random iv failed");
	case PackageError::NotAPackage: return QStringLiteral("not a settings package");
	case PackageError::DecryptFailed: return QStringLiteral("package decryption failed");
	case PackageError::DeflateFailed: return QStringLiteral("gzip compression failed");
	case PackageError::InflateFailed: return QStringLiteral("gzip decompression failed");
	case PackageError::PlainTooLarge: return QStringLiteral("settings package too large");
	case PackageError::JsonInvalid: return QStringLiteral("invalid settings JSON");
	}
	return QStringLiteral("unknown error");
}

PackageBytesResult EncodePackage(
		const QByteArray &key,
		const QByteArray &plain,
		const QByteArray &iv) {
	auto result = PackageBytesResult();
	if (key.size() != kPackageKeySize) {
		result.error = PackageError::InvalidKey;
		return result;
	} else if (!iv.isEmpty() && iv.size() != kPackageIvSize) {
		result.error = PackageError::InvalidIv;
		return result;
	}
	auto compressedOk = false;
	const auto compressed = GzipCompress(plain, &compressedOk);
	if (!compressedOk) {
		result.error = PackageError::DeflateFailed;
		return result;
	}
	auto nonce = iv;
	if (nonce.isEmpty()) {
		nonce.resize(kPackageIvSize);
		if (RAND_bytes(
				reinterpret_cast<unsigned char *>(nonce.data()),
				nonce.size()) != 1) {
			result.error = PackageError::RandomFailed;
			return result;
		}
	}

	auto out = QByteArray(
		kPackageMagicSize + kPackageIvSize + compressed.size() + kPackageTagSize,
		Qt::Uninitialized);
	memcpy(out.data(), kMagicBytes, kPackageMagicSize);
	memcpy(out.data() + kPackageMagicSize, nonce.constData(), kPackageIvSize);
	auto *ciphertext = out.data() + kPackageMagicSize + kPackageIvSize;
	auto *tag = ciphertext + compressed.size();

	auto *context = EVP_CIPHER_CTX_new();
	if (!context) {
		result.error = PackageError::DeflateFailed;
		return result;
	}
	auto ok = EVP_EncryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1;
	ok = ok && (EVP_CIPHER_CTX_ctrl(
			context,
			EVP_CTRL_GCM_SET_IVLEN,
			kPackageIvSize,
			nullptr) == 1);
	ok = ok && (EVP_EncryptInit_ex(
			context,
			nullptr,
			nullptr,
			reinterpret_cast<const unsigned char *>(key.constData()),
			reinterpret_cast<const unsigned char *>(nonce.constData())) == 1);
	auto length = 0;
	ok = ok && (EVP_EncryptUpdate(
			context,
			nullptr,
			&length,
			reinterpret_cast<const unsigned char *>(kMagicBytes),
			kPackageMagicSize) == 1);
	const auto *input = reinterpret_cast<const unsigned char *>(compressed.constData());
	auto *output = reinterpret_cast<unsigned char *>(ciphertext);
	auto written = qsizetype(0);
	auto remaining = compressed.size();
	while (ok && remaining > 0) {
		const auto chunk = std::min<qsizetype>(
			remaining,
			std::numeric_limits<int>::max() - 32);
		ok = EVP_EncryptUpdate(
			context,
			output + written,
			&length,
			input + written,
			int(chunk)) == 1;
		written += length;
		remaining -= chunk;
	}
	auto finalLength = 0;
	ok = ok && (EVP_EncryptFinal_ex(
			context,
			output + written,
			&finalLength) == 1);
	written += finalLength;
	ok = ok && (written == compressed.size());
	ok = ok && (EVP_CIPHER_CTX_ctrl(
			context,
			EVP_CTRL_GCM_GET_TAG,
			kPackageTagSize,
			tag) == 1);
	EVP_CIPHER_CTX_free(context);
	if (!ok) {
		result.error = PackageError::DeflateFailed;
		return result;
	}
	result.bytes = std::move(out);
	return result;
}

PackagePlainResult DecodePackage(
		const QByteArray &key,
		const QByteArray &package) {
	auto result = PackagePlainResult();
	if (key.size() != kPackageKeySize) {
		result.error = PackageError::InvalidKey;
		return result;
	} else if (package.size() < kPackageMinSize) {
		result.error = PackageError::NotAPackage;
		return result;
	} else if (memcmp(package.constData(), kMagicBytes, kPackageMagicSize) != 0) {
		result.error = PackageError::NotAPackage;
		return result;
	}
	const auto *nonce = reinterpret_cast<const unsigned char *>(
		package.constData() + kPackageMagicSize);
	const auto *ciphertext = reinterpret_cast<const unsigned char *>(
		package.constData() + kPackageMagicSize + kPackageIvSize);
	const auto ciphertextSize = package.size()
		- kPackageMagicSize - kPackageIvSize - kPackageTagSize;
	const auto *tag = reinterpret_cast<const unsigned char *>(
		package.constData() + package.size() - kPackageTagSize);

	auto compressed = QByteArray(ciphertextSize, Qt::Uninitialized);
	auto *context = EVP_CIPHER_CTX_new();
	if (!context) {
		result.error = PackageError::DecryptFailed;
		return result;
	}
	auto ok = EVP_DecryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1;
	ok = ok && (EVP_CIPHER_CTX_ctrl(
			context,
			EVP_CTRL_GCM_SET_IVLEN,
			kPackageIvSize,
			nullptr) == 1);
	ok = ok && (EVP_DecryptInit_ex(
			context,
			nullptr,
			nullptr,
			reinterpret_cast<const unsigned char *>(key.constData()),
			nonce) == 1);
	auto length = 0;
	ok = ok && (EVP_DecryptUpdate(
			context,
			nullptr,
			&length,
			reinterpret_cast<const unsigned char *>(kMagicBytes),
			kPackageMagicSize) == 1);
	auto *output = reinterpret_cast<unsigned char *>(compressed.data());
	auto written = qsizetype(0);
	auto remaining = ciphertextSize;
	while (ok && remaining > 0) {
		const auto chunk = std::min<qsizetype>(
			remaining,
			std::numeric_limits<int>::max() - 32);
		ok = EVP_DecryptUpdate(
			context,
			output + written,
			&length,
			ciphertext + written,
			int(chunk)) == 1;
		written += length;
		remaining -= chunk;
	}
	ok = ok && (EVP_CIPHER_CTX_ctrl(
			context,
			EVP_CTRL_GCM_SET_TAG,
			kPackageTagSize,
			const_cast<unsigned char *>(tag)) == 1);
	auto finalLength = 0;
	ok = ok && (EVP_DecryptFinal_ex(
			context,
			output + written,
			&finalLength) > 0);
	written += finalLength;
	EVP_CIPHER_CTX_free(context);
	if (!ok || written != ciphertextSize) {
		result.error = PackageError::DecryptFailed;
		return result;
	}
	auto inflateError = PackageError::None;
	auto plain = GzipDecompress(compressed, kMaxPlainSize, &inflateError);
	if (inflateError != PackageError::None) {
		result.error = inflateError;
		return result;
	}
	result.plain = std::move(plain);
	return result;
}

SettingsEncodedResult EncodeSettingsPackage(
		const QByteArray &key,
		const Json &settings,
		const QByteArray &iv) {
	auto result = SettingsEncodedResult();
	if (!settings.IsObject()) {
		result.error = PackageError::JsonInvalid;
		result.detail = QStringLiteral("settings must be a JSON object");
		return result;
	}
	auto encoded = EncodePackage(key, settings.ToJson(), iv);
	result.error = encoded.error;
	if (encoded.Ok()) {
		result.package = std::move(encoded.bytes);
	}
	return result;
}

SettingsDecodedResult DecodeSettingsPackage(
		const QByteArray &key,
		const QByteArray &package) {
	auto result = SettingsDecodedResult();
	auto decoded = DecodePackage(key, package);
	result.error = decoded.error;
	if (!decoded.Ok()) {
		return result;
	}
	QString error;
	auto document = Json::ParseObject(decoded.plain, &error);
	if (!document) {
		result.error = PackageError::JsonInvalid;
		result.detail = error;
		return result;
	}
	result.document = std::move(*document);
	return result;
}

} // namespace Nagram::Ngs
