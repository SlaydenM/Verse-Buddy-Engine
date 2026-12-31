#pragma once

#include "../global_state.hpp"

namespace classifiers {

using Prompt = GlobalState::Prompt;

class QuestionClassifier {
public:
    static bool is_question(Prompt prompt);
    static void classify_prompt(Prompt prompt);
};

} // namespace classifiers
