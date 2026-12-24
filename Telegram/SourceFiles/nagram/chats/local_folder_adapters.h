#pragma once

#include "nagram/ngs/folders.h"

namespace Nagram::Chats {

enum class SourcePeerKind {
	Other,
	User,
	Chat,
	Channel,
	Self,
};

struct SourcePeer {
	SourcePeerKind kind = SourcePeerKind::Other;
	qint64 id = 0;
	qint64 accessHash = 0;
};

// Desktop MTP input peer -> stored NGS peer. Own account (Self) is stored as
// a positive InputPeerUser because Android filter storage resolves it that way.
[[nodiscard]] Ngs::InputPeer ToNgsInputPeer(
	const SourcePeer &peer,
	qint64 selfId,
	qint64 selfAccessHash);

enum class TargetPeerKind {
	None,
	User,
	Chat,
	Channel,
	Self,
};

struct TargetPeer {
	TargetPeerKind kind = TargetPeerKind::None;
	qint64 id = 0;
	qint64 accessHash = 0;
};

// Stored NGS peer -> desktop peer lookup description.
[[nodiscard]] TargetPeer ToTargetPeer(const Ngs::InputPeer &peer);

} // namespace Nagram::Chats
