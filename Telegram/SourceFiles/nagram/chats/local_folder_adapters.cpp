#include "nagram/chats/local_folder_adapters.h"

namespace Nagram::Chats {

Ngs::InputPeer ToNgsInputPeer(
		const SourcePeer &peer,
		qint64 selfId,
		qint64 selfAccessHash) {
	switch (peer.kind) {
	case SourcePeerKind::User:
		return Ngs::InputPeer::MakeUser(peer.id, peer.accessHash);
	case SourcePeerKind::Chat:
		return Ngs::InputPeer::MakeChat(peer.id);
	case SourcePeerKind::Channel:
		return Ngs::InputPeer::MakeChannel(peer.id, peer.accessHash);
	case SourcePeerKind::Self:
		return Ngs::InputPeer::MakeUser(selfId, selfAccessHash);
	case SourcePeerKind::Other:
		return Ngs::InputPeer::MakeEmpty();
	}
	return Ngs::InputPeer::MakeEmpty();
}

TargetPeer ToTargetPeer(const Ngs::InputPeer &peer) {
	using Kind = Ngs::InputPeer::Kind;
	switch (peer.kind) {
	case Kind::User:
		return { TargetPeerKind::User, peer.id, peer.accessHash };
	case Kind::Channel:
		return { TargetPeerKind::Channel, peer.id, peer.accessHash };
	case Kind::Chat:
		return { TargetPeerKind::Chat, peer.id, 0 };
	case Kind::Self:
		return { TargetPeerKind::Self, 0, 0 };
	case Kind::Empty:
	case Kind::Raw:
		return { TargetPeerKind::None, 0, 0 };
	}
	return { TargetPeerKind::None, 0, 0 };
}

} // namespace Nagram::Chats
