#include "app/builder/save_prompt_view.h"

#include "runtime/ui/save_question.h"

namespace caliper_host {

std::optional<caliper_builder::SaveAnswer> draw_save_prompt(std::optional<caliper_builder::SaveQuestion> shown) {
    if (shown && shown->state == caliper_builder::SaveQuestion::State::naming) shown.reset();
    return caliper_ui::draw_save_question(shown);
}

}  // namespace caliper_host
