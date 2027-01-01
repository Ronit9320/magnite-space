#pragma once
#include <QString>

// How a reply is laid out, the popups' shape and placement, archived chats, and the context card.
// Run alone with MAGNITE_CHATUI_CHECK=1 ./build/magnite-app --ui-check [captures].
int runChatUiChecks(const QString &captures);
