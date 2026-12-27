// The conversation as data (chat_conversation.h), without a chat: the names of the states.
#include "app/chat/chat_conversation.h"

#include <doctest/doctest.h>

using namespace caliper_host;

TEST_CASE("side chat data: a state's name in the header reads back as the state, and none as idle") {
    for (ChatState s : {ChatState::no_agent, ChatState::idle, ChatState::starting, ChatState::ready, ChatState::running,
                        ChatState::cancelling, ChatState::needs_login, ChatState::exited, ChatState::failed}) {
        ChatState back = s == ChatState::idle ? ChatState::failed : ChatState::idle;
        REQUIRE(chat_state_from_name(chat_state_name(s), &back));
        CHECK(back == s);
    }
    // Before the chat is made: a window may send, as chat.send makes the chat.
    ChatState none = ChatState::no_agent;
    REQUIRE(chat_state_from_name(ChatHeader{}.state, &none));
    CHECK(none == ChatState::idle);
    ChatState other = ChatState::ready;
    CHECK_FALSE(chat_state_from_name("stopped", &other));
    CHECK(other == ChatState::ready);
}
