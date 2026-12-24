#include "nagram/ngs/json.h"

#include <QtCore/QStringList>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace Nagram::Ngs {
namespace {

qint64 JavaDoubleToLong(double value) {
	if (std::isnan(value)) {
		return 0;
	} else if (value >= 9223372036854775808.0) {
		return std::numeric_limits<qint64>::max();
	} else if (value <= -9223372036854775808.0) {
		return std::numeric_limits<qint64>::min();
	}
	return static_cast<qint64>(value);
}

qint32 JavaDoubleToInt(double value) {
	if (std::isnan(value)) {
		return 0;
	} else if (value >= 2147483647.0) {
		return std::numeric_limits<qint32>::max();
	} else if (value <= -2147483648.0) {
		return std::numeric_limits<qint32>::min();
	}
	return static_cast<qint32>(value);
}

class Parser {
public:
	explicit Parser(QString text) : text_(std::move(text)) {
	}

	std::optional<Json> ParseDocument(QString *error) {
		SkipSpace();
		auto result = ParseValue();
		if (!result) {
			SetError(error);
			return std::nullopt;
		}
		SkipSpace();
		if (pos_ != text_.size()) {
			Fail(QStringLiteral("trailing data"));
			SetError(error);
			return std::nullopt;
		}
		return result;
	}

private:
	static constexpr int kMaxNesting = 64;

	struct DepthGuard {
		int &depth;
		explicit DepthGuard(int &depth) : depth(depth) {
		}
		~DepthGuard() {
			--depth;
		}
	};

	static bool IsSpace(QChar ch) {
		return (ch == u' ') || (ch == u'\t') || (ch == u'\n') || (ch == u'\r');
	}

	void SkipSpace() {
		while (pos_ < text_.size() && IsSpace(text_[pos_])) {
			++pos_;
		}
	}

	void Fail(const QString &message) {
		if (error_.isEmpty()) {
			error_ = message + QStringLiteral(" at ") + QString::number(pos_);
		}
	}

	void SetError(QString *error) const {
		if (error) {
			*error = error_.isEmpty() ? QStringLiteral("invalid JSON") : error_;
		}
	}

	std::optional<Json> ParseValue() {
		SkipSpace();
		if (pos_ >= text_.size()) {
			Fail(QStringLiteral("unexpected end"));
			return std::nullopt;
		}
		const auto ch = text_[pos_];
		switch (ch.unicode()) {
		case '{':
			return ParseObject();
		case '[':
			return ParseArray();
		case '"':
		case '\'':
			return ParseString();
		default:
			return ParseLiteral();
		}
	}

	std::optional<Json> ParseObject() {
		if (depth_ >= kMaxNesting) {
			Fail(QStringLiteral("nesting too deep"));
			return std::nullopt;
		}
		++depth_;
		const auto guard = DepthGuard(depth_);
		++pos_;
		auto result = Json::MakeObject();
		SkipSpace();
		if (pos_ < text_.size() && text_[pos_] == u'}') {
			++pos_;
			return result;
		}
		while (true) {
			auto name = ParseValue();
			if (!name || !name->IsString()) {
				Fail(QStringLiteral("object key must be a string"));
				return std::nullopt;
			}
			SkipSpace();
			if (pos_ >= text_.size() || text_[pos_] != u':') {
				Fail(QStringLiteral("expected ':'"));
				return std::nullopt;
			}
			++pos_;
			auto value = ParseValue();
			if (!value) {
				return std::nullopt;
			}
			result.Insert(name->AsString(), std::move(*value));
			SkipSpace();
			if (pos_ >= text_.size()) {
				Fail(QStringLiteral("unterminated object"));
				return std::nullopt;
			}
			if (text_[pos_] == u',') {
				++pos_;
				continue;
			} else if (text_[pos_] == u'}') {
				++pos_;
				return result;
			}
			Fail(QStringLiteral("expected ',' or '}'"));
			return std::nullopt;
		}
	}

	std::optional<Json> ParseArray() {
		if (depth_ >= kMaxNesting) {
			Fail(QStringLiteral("nesting too deep"));
			return std::nullopt;
		}
		++depth_;
		const auto guard = DepthGuard(depth_);
		++pos_;
		auto result = Json::MakeArray();
		SkipSpace();
		if (pos_ < text_.size() && text_[pos_] == u']') {
			++pos_;
			return result;
		}
		while (true) {
			auto value = ParseValue();
			if (!value) {
				return std::nullopt;
			}
			result.Append(std::move(*value));
			SkipSpace();
			if (pos_ >= text_.size()) {
				Fail(QStringLiteral("unterminated array"));
				return std::nullopt;
			}
			if (text_[pos_] == u',') {
				++pos_;
				continue;
			} else if (text_[pos_] == u']') {
				++pos_;
				return result;
			}
			Fail(QStringLiteral("expected ',' or ']'"));
			return std::nullopt;
		}
	}

	static int HexValue(QChar ch) {
		const auto c = ch.unicode();
		if (c >= '0' && c <= '9') {
			return c - '0';
		} else if (c >= 'a' && c <= 'f') {
			return c - 'a' + 10;
		} else if (c >= 'A' && c <= 'F') {
			return c - 'A' + 10;
		}
		return -1;
	}

	std::optional<Json> ParseString() {
		const auto quote = text_[pos_++];
		QString result;
		while (pos_ < text_.size()) {
			const auto ch = text_[pos_++];
			if (ch == quote) {
				return Json::MakeString(std::move(result));
			}
			if (ch == u'\\') {
				if (pos_ >= text_.size()) {
					Fail(QStringLiteral("unterminated escape"));
					return std::nullopt;
				}
				const auto escaped = text_[pos_++];
				switch (escaped.unicode()) {
				case 'b': result.append(u'\b'); break;
				case 'f': result.append(u'\f'); break;
				case 'n': result.append(u'\n'); break;
				case 'r': result.append(u'\r'); break;
				case 't': result.append(u'\t'); break;
				case 'u': {
					if (pos_ + 4 > text_.size()) {
						Fail(QStringLiteral("bad unicode escape"));
						return std::nullopt;
					}
					int code = 0;
					for (int i = 0; i != 4; ++i) {
						const auto digit = HexValue(text_[pos_++]);
						if (digit < 0) {
							Fail(QStringLiteral("bad unicode escape"));
							return std::nullopt;
						}
						code = (code << 4) | digit;
					}
					result.append(QChar(ushort(code)));
					break;
				}
				case '"':
				case '\'':
				case '\\':
				case '/':
					result.append(escaped);
					break;
				default:
					Fail(QStringLiteral("bad escape"));
					return std::nullopt;
				}
			} else {
				result.append(ch);
			}
		}
		Fail(QStringLiteral("unterminated string"));
		return std::nullopt;
	}

	std::optional<Json> ParseLiteral() {
		const auto start = pos_;
		const QString excluded = QStringLiteral("{}[]/\\:,=;# \t\f\r\n");
		while (pos_ < text_.size() && !excluded.contains(text_[pos_])) {
			++pos_;
		}
		const auto literal = text_.mid(start, pos_ - start);
		if (literal.isEmpty()) {
			Fail(QStringLiteral("expected a value"));
			return std::nullopt;
		}
		if (literal.compare(QStringLiteral("null"), Qt::CaseInsensitive) == 0) {
			return Json::MakeNull();
		} else if (literal.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0) {
			return Json::MakeBool(true);
		} else if (literal.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0) {
			return Json::MakeBool(false);
		}

		// JSONTokener.readLiteral(): try an integral type first when there is
		// no decimal point, honouring 0x and leading-zero octal like Android.
		if (!literal.contains(u'.')) {
			auto number = literal;
			auto base = 10;
			if (number.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
				number = number.mid(2);
				base = 16;
			} else if (number.size() > 1 && number.startsWith(u'0')) {
				number = number.mid(1);
				base = 8;
			}
			auto ok = false;
			const auto integral = number.toLongLong(&ok, base);
			if (ok) {
				if (integral >= std::numeric_limits<qint32>::min()
					&& integral <= std::numeric_limits<qint32>::max()) {
					return Json::MakeInt(qint32(integral));
				}
				return Json::MakeLong(integral);
			}
		}

		auto ok = false;
		auto floating = literal.toDouble(&ok);
		if (ok) {
			return Json::MakeDouble(floating);
		}
		// Android's JSONTokener returns unquoted unknown literals as strings.
		return Json::MakeString(literal);
	}

	QString text_;
	qsizetype pos_ = 0;
	int depth_ = 0;
	QString error_;
};

} // namespace

Json::Json() = default;

Json Json::MakeNull() {
	return Json();
}

Json Json::MakeBool(bool value) {
	auto result = Json();
	result.type_ = Type::Bool;
	result.bool_ = value;
	return result;
}

Json Json::MakeInt(qint32 value) {
	auto result = Json();
	result.type_ = Type::Int;
	result.int_ = value;
	return result;
}

Json Json::MakeLong(qint64 value) {
	auto result = Json();
	result.type_ = Type::Long;
	result.long_ = value;
	return result;
}

Json Json::MakeDouble(double value) {
	auto result = Json();
	result.type_ = Type::Double;
	result.double_ = value;
	return result;
}

Json Json::MakeString(QString value) {
	auto result = Json();
	result.type_ = Type::String;
	result.string_ = std::move(value);
	return result;
}

Json Json::MakeArray(ArrayData values) {
	auto result = Json();
	result.type_ = Type::Array;
	result.array_ = std::move(values);
	return result;
}

Json Json::MakeObject(ObjectData members) {
	auto result = Json();
	result.type_ = Type::Object;
	result.object_ = std::move(members);
	return result;
}

Json::Type Json::GetType() const {
	return type_;
}

bool Json::IsNull() const { return type_ == Type::Null; }
bool Json::IsBool() const { return type_ == Type::Bool; }
bool Json::IsNumber() const {
	return (type_ == Type::Int) || (type_ == Type::Long) || (type_ == Type::Double);
}
bool Json::IsInt() const { return type_ == Type::Int; }
bool Json::IsLong() const { return type_ == Type::Long; }
bool Json::IsDouble() const { return type_ == Type::Double; }
bool Json::IsString() const { return type_ == Type::String; }
bool Json::IsArray() const { return type_ == Type::Array; }
bool Json::IsObject() const { return type_ == Type::Object; }

bool Json::AsBool(bool fallback) const {
	if (type_ == Type::Bool) {
		return bool_;
	} else if (type_ == Type::String) {
		if (string_.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0) {
			return true;
		} else if (string_.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0) {
			return false;
		}
	}
	return fallback;
}

qint64 Json::AsInt64(qint64 fallback) const {
	switch (type_) {
	case Type::Int: return int_;
	case Type::Long: return long_;
	case Type::Double: return JavaDoubleToLong(double_);
	case Type::String: {
		auto ok = false;
		const auto value = string_.toDouble(&ok);
		if (ok) {
			return JavaDoubleToLong(value);
		}
		return fallback;
	}
	default: return fallback;
	}
}

qint32 Json::AsInt32(qint32 fallback) const {
	switch (type_) {
	case Type::Int: return int_;
	case Type::Long: return qint32(long_);
	case Type::Double: return JavaDoubleToInt(double_);
	case Type::String: {
		auto ok = false;
		const auto value = string_.toDouble(&ok);
		if (ok) {
			return JavaDoubleToInt(value);
		}
		return fallback;
	}
	default: return fallback;
	}
}

std::optional<qint32> Json::TryInt32() const {
	switch (type_) {
	case Type::Int: return int_;
	case Type::Long: return qint32(long_);
	case Type::Double: return JavaDoubleToInt(double_);
	case Type::String: {
		auto ok = false;
		const auto value = string_.toDouble(&ok);
		return ok ? std::make_optional(JavaDoubleToInt(value)) : std::nullopt;
	}
	default: return std::nullopt;
	}
}

std::optional<qint64> Json::TryInt64() const {
	switch (type_) {
	case Type::Int: return qint64(int_);
	case Type::Long: return long_;
	case Type::Double: return JavaDoubleToLong(double_);
	case Type::String: {
		auto ok = false;
		const auto value = string_.toDouble(&ok);
		return ok ? std::make_optional(JavaDoubleToLong(value)) : std::nullopt;
	}
	default: return std::nullopt;
	}
}

double Json::AsDouble(double fallback) const {
	switch (type_) {
	case Type::Int: return double(int_);
	case Type::Long: return double(long_);
	case Type::Double: return double_;
	case Type::String: {
		auto ok = false;
		const auto value = string_.toDouble(&ok);
		return ok ? value : fallback;
	}
	default: return fallback;
	}
}

const QString &Json::AsString() const {
	return string_;
}

const Json::ArrayData &Json::AsArray() const {
	return array_;
}

Json::ArrayData &Json::AsArray() {
	return array_;
}

const Json::ObjectData &Json::AsObject() const {
	return object_;
}

Json::ObjectData &Json::AsObject() {
	return object_;
}

const Json *Json::Find(const QString &key) const {
	if (type_ != Type::Object) {
		return nullptr;
	}
	for (const auto &member : object_) {
		if (member.first == key) {
			return &member.second;
		}
	}
	return nullptr;
}

Json *Json::Find(const QString &key) {
	if (type_ != Type::Object) {
		return nullptr;
	}
	for (auto &member : object_) {
		if (member.first == key) {
			return &member.second;
		}
	}
	return nullptr;
}

bool Json::Has(const QString &key) const {
	return Find(key) != nullptr;
}

Json &Json::Insert(const QString &key, Json value) {
	if (type_ != Type::Object) {
		type_ = Type::Object;
		object_.clear();
	}
	for (auto &member : object_) {
		if (member.first == key) {
			member.second = std::move(value);
			return *this;
		}
	}
	object_.push_back({ key, std::move(value) });
	return *this;
}

bool Json::Remove(const QString &key) {
	for (auto i = object_.begin(); i != object_.end(); ++i) {
		if (i->first == key) {
			object_.erase(i);
			return true;
		}
	}
	return false;
}

void Json::Append(Json value) {
	if (type_ != Type::Array) {
		type_ = Type::Array;
		array_.clear();
	}
	array_.push_back(std::move(value));
}

qsizetype Json::Size() const {
	if (type_ == Type::Array) {
		return array_.size();
	} else if (type_ == Type::Object) {
		return object_.size();
	}
	return 0;
}

QString Json::Quote(const QString &value) {
	QString out;
	out.reserve(value.size() + 2);
	out.append(u'"');
	for (const auto ch : value) {
		const auto code = ch.unicode();
		switch (code) {
		case '"': out.append(QStringLiteral("\\\"")); break;
		case '\\': out.append(QStringLiteral("\\\\")); break;
		case '/': out.append(QStringLiteral("\\/")); break;
		case '\b': out.append(QStringLiteral("\\b")); break;
		case '\f': out.append(QStringLiteral("\\f")); break;
		case '\n': out.append(QStringLiteral("\\n")); break;
		case '\r': out.append(QStringLiteral("\\r")); break;
		case '\t': out.append(QStringLiteral("\\t")); break;
		default:
			if (code <= 0x1F) {
				out.append(QStringLiteral("\\u"));
				static constexpr auto hex = "0123456789abcdef";
				out.append(QChar(hex[(code >> 12) & 0xF]));
				out.append(QChar(hex[(code >> 8) & 0xF]));
				out.append(QChar(hex[(code >> 4) & 0xF]));
				out.append(QChar(hex[code & 0xF]));
			} else {
				out.append(ch);
			}
			break;
		}
	}
	out.append(u'"');
	return out;
}

QString Json::JavaDoubleToString(double value) {
	if (std::isnan(value)) {
		return QStringLiteral("NaN");
	} else if (std::isinf(value)) {
		return (value < 0)
			? QStringLiteral("-Infinity")
			: QStringLiteral("Infinity");
	} else if (value == 0.0) {
		return std::signbit(value)
			? QStringLiteral("-0.0")
			: QStringLiteral("0.0");
	}
	char buffer[64];
	const auto result = std::to_chars(
		buffer,
		buffer + sizeof(buffer),
		value,
		std::chars_format::scientific);
	if (result.ec != std::errc()) {
		return QString::number(value, 'g', 17);
	}
	auto text = QString::fromLatin1(buffer, int(result.ptr - buffer));
	auto negative = text.startsWith(u'-');
	if (negative) {
		text.remove(0, 1);
	}
	const auto epos = text.indexOf(u'e');
	if (epos < 0) {
		return QString::number(value, 'g', 17);
	}
	auto digits = text.left(epos);
	const auto exponent = text.mid(epos + 1).toInt();
	digits.remove(u'.');
	while (digits.size() > 1 && digits.endsWith(u'0')) {
		digits.chop(1);
	}
	QString out;
	if (negative) {
		out.append(u'-');
	}
	if (exponent >= -3 && exponent < 7) {
		if (exponent >= 0) {
			const auto integerDigits = exponent + 1;
			if (digits.size() <= integerDigits) {
				out.append(digits);
				out.append(QString(integerDigits - digits.size(), u'0'));
				out.append(QStringLiteral(".0"));
			} else {
				out.append(digits.left(integerDigits));
				out.append(u'.');
				out.append(digits.mid(integerDigits));
			}
		} else {
			out.append(QStringLiteral("0."));
			out.append(QString(-exponent - 1, u'0'));
			out.append(digits);
		}
	} else {
		out.append(digits[0]);
		out.append(u'.');
		if (digits.size() > 1) {
			out.append(digits.mid(1));
		} else {
			out.append(u'0');
		}
		out.append(u'E');
		out.append(QString::number(exponent));
	}
	return out;
}

QString Json::NumberToStringForOutput(double value) {
	if (std::isnan(value) || std::isinf(value)) {
		return QStringLiteral("null");
	}
	if (value == 0.0 && std::signbit(value)) {
		return QStringLiteral("-0");
	}
	const auto integral = JavaDoubleToLong(value);
	if (value == double(integral)) {
		return QString::number(integral);
	}
	return JavaDoubleToString(value);
}

QString Json::JavaStringValue(const Json &value) {
	switch (value.GetType()) {
	case Type::Null: return QStringLiteral("null");
	case Type::Bool: return value.bool_ ? QStringLiteral("true") : QStringLiteral("false");
	case Type::Int: return QString::number(value.int_);
	case Type::Long: return QString::number(value.long_);
	case Type::Double: return JavaDoubleToString(value.double_);
	case Type::String: return value.string_;
	case Type::Array:
	case Type::Object: return value.ToJsonString();
	}
	return QString();
}

void Json::Write(QString &out) const {
	switch (type_) {
	case Type::Null:
		out.append(QStringLiteral("null"));
		break;
	case Type::Bool:
		out.append(bool_ ? QStringLiteral("true") : QStringLiteral("false"));
		break;
	case Type::Int:
		out.append(QString::number(int_));
		break;
	case Type::Long:
		out.append(QString::number(long_));
		break;
	case Type::Double:
		out.append(NumberToStringForOutput(double_));
		break;
	case Type::String:
		out.append(Quote(string_));
		break;
	case Type::Array:
		out.append(u'[');
		for (auto i = qsizetype(0); i != array_.size(); ++i) {
			if (i != 0) {
				out.append(u',');
			}
			array_[i].Write(out);
		}
		out.append(u']');
		break;
	case Type::Object:
		out.append(u'{');
		for (auto i = qsizetype(0); i != object_.size(); ++i) {
			if (i != 0) {
				out.append(u',');
			}
			out.append(Quote(object_[i].first));
			out.append(u':');
			object_[i].second.Write(out);
		}
		out.append(u'}');
		break;
	}
}

QString Json::ToJsonString() const {
	QString out;
	Write(out);
	return out;
}

QByteArray Json::ToJson() const {
	return ToJsonString().toUtf8();
}

QString Json::Canonical() const {
	if (type_ == Type::Object) {
		auto keys = QVector<const Member *>();
		keys.reserve(object_.size());
		for (const auto &member : object_) {
			keys.push_back(&member);
		}
		// Java TreeSet<String> natural order is UTF-16 code unit order;
		// QString::operator< compares UTF-16 code units.
		std::sort(keys.begin(), keys.end(), [](const Member *a, const Member *b) {
			return a->first < b->first;
		});
		QString out;
		out.append(u'{');
		for (const auto *member : keys) {
			out.append(Quote(member->first));
			out.append(u':');
			out.append(member->second.Canonical());
			out.append(u',');
		}
		out.append(u'}');
		return out;
	} else if (type_ == Type::Array) {
		QString out;
		out.append(u'[');
		for (const auto &item : array_) {
			out.append(item.Canonical());
			out.append(u',');
		}
		out.append(u']');
		return out;
	}
	return Quote(JavaStringValue(*this));
}

std::optional<Json> Json::Parse(const QByteArray &utf8, QString *error) {
	return Parse(QString::fromUtf8(utf8), error);
}

std::optional<Json> Json::Parse(const QString &text, QString *error) {
	auto parser = Parser(text);
	return parser.ParseDocument(error);
}

std::optional<Json> Json::Parse(const char *utf8, QString *error) {
	return Parse(QByteArray(utf8), error);
}

std::optional<Json> Json::ParseObject(const QByteArray &utf8, QString *error) {
	return ParseObject(QString::fromUtf8(utf8), error);
}

std::optional<Json> Json::ParseObject(const char *utf8, QString *error) {
	return ParseObject(QByteArray(utf8), error);
}

std::optional<Json> Json::ParseObject(const QString &text, QString *error) {
	auto result = Parse(text, error);
	if (!result) {
		return std::nullopt;
	} else if (!result->IsObject()) {
		if (error) {
			*error = QStringLiteral("not a JSON object");
		}
		return std::nullopt;
	}
	return result;
}

} // namespace Nagram::Ngs
