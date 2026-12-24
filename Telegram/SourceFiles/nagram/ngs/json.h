#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <optional>

namespace Nagram::Ngs {

// A small JSON value that follows the behaviour of Android's org.json
// (libcore json) closely enough for Nagram's settings sync:
//  - object members keep insertion order and duplicate keys replace in place;
//  - integers are parsed as Integer -> Long -> Double, like JSONTokener;
//  - JSONObject.quote / JSONStringer escape '/', '"', '\' and control chars;
//  - numbers are written the way JSONObject.numberToString / Double.toString do.
class Json {
public:
    enum class Type {
        Null,
        Bool,
        Int,
        Long,
        Double,
        String,
        Array,
        Object,
    };

    using ArrayData = QVector<Json>;
    using Member = QPair<QString, Json>;
    using ObjectData = QVector<Member>;

    Json();

    static Json MakeNull();
    static Json MakeBool(bool value);
    static Json MakeInt(qint32 value);
    static Json MakeLong(qint64 value);
    static Json MakeDouble(double value);
    static Json MakeString(QString value);
    static Json MakeArray(ArrayData values = {});
    static Json MakeObject(ObjectData members = {});

    [[nodiscard]] Type GetType() const;
    [[nodiscard]] bool IsNull() const;
    [[nodiscard]] bool IsBool() const;
    [[nodiscard]] bool IsNumber() const;
    [[nodiscard]] bool IsInt() const;
    [[nodiscard]] bool IsLong() const;
    [[nodiscard]] bool IsDouble() const;
    [[nodiscard]] bool IsString() const;
    [[nodiscard]] bool IsArray() const;
    [[nodiscard]] bool IsObject() const;

    // Java Number / JSONObject coercion semantics.
    [[nodiscard]] bool AsBool(bool fallback = false) const;
    [[nodiscard]] qint64 AsInt64(qint64 fallback = 0) const;
    [[nodiscard]] qint32 AsInt32(qint32 fallback = 0) const;
    [[nodiscard]] double AsDouble(double fallback = 0.0) const;
    // JSON.toInteger / JSON.toLong: nullopt when the value cannot be coerced.
    [[nodiscard]] std::optional<qint32> TryInt32() const;
    [[nodiscard]] std::optional<qint64> TryInt64() const;
    [[nodiscard]] const QString &AsString() const;

    [[nodiscard]] const ArrayData &AsArray() const;
    [[nodiscard]] ArrayData &AsArray();
    [[nodiscard]] const ObjectData &AsObject() const;
    [[nodiscard]] ObjectData &AsObject();

    // Object access. Find returns nullptr when the member is absent.
    [[nodiscard]] const Json *Find(const QString &key) const;
    [[nodiscard]] Json *Find(const QString &key);
    [[nodiscard]] bool Has(const QString &key) const;
    Json &Insert(const QString &key, Json value);
    bool Remove(const QString &key);

    // Array helpers.
    void Append(Json value);
    [[nodiscard]] qsizetype Size() const;

    [[nodiscard]] QString ToJsonString() const;
    [[nodiscard]] QByteArray ToJson() const;

    // SettingsSync.canonical(): sorted keys, every scalar quoted as
    // JSONObject.quote(String.valueOf(value)), trailing comma after every
    // object member and array element.
    [[nodiscard]] QString Canonical() const;

    // JSONObject.quote / JSONStringer.string.
    [[nodiscard]] static QString Quote(const QString &value);

    // String.valueOf(Number) for Double (Java Double.toString).
    [[nodiscard]] static QString JavaDoubleToString(double value);

    // JSONObject.numberToString(Double), used when writing JSON text.
    [[nodiscard]] static QString NumberToStringForOutput(double value);

    // String.valueOf(value) for the scalar branch of canonical().
    [[nodiscard]] static QString JavaStringValue(const Json &value);

    // org.json JSONTokener-compatible parse. Returns nullopt on syntax error.
    [[nodiscard]] static std::optional<Json> Parse(
        const QByteArray &utf8,
        QString *error = nullptr);
    [[nodiscard]] static std::optional<Json> Parse(
        const QString &text,
        QString *error = nullptr);
    [[nodiscard]] static std::optional<Json> Parse(
        const char *utf8,
        QString *error = nullptr);
    [[nodiscard]] static std::optional<Json> ParseObject(
        const QByteArray &utf8,
        QString *error = nullptr);
    [[nodiscard]] static std::optional<Json> ParseObject(
        const QString &text,
        QString *error = nullptr);
    [[nodiscard]] static std::optional<Json> ParseObject(
        const char *utf8,
        QString *error = nullptr);

private:
    void Write(QString &out) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    qint32 int_ = 0;
    qint64 long_ = 0;
    double double_ = 0.0;
    QString string_;
    ArrayData array_;
    ObjectData object_;
};

} // namespace Nagram::Ngs
