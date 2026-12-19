#pragma once

#include "word.hpp"
#include "../lowering/lowering.hpp"

#include <map>

namespace q3a::four_state {

using Frame = std::map<std::string, Word>;

void require_combinational_project(const std::vector<frontend::SyntaxUnit>& units,
                                   const elaboration::ElaboratedModule& top,
                                   bool sampled = false, bool assertions = false);
Word decode_literal(const lowering::TypedExpression& expression);
Word evaluate_constant(const lowering::TypedExpression& expression);
void prune_unused_undriven_storage(lowering::TIRModule& model);
std::vector<const lowering::TIREquation*> schedule_combinational(const lowering::TIRModule& model);
Frame initialized_state(const lowering::TIRModule& model);
Frame evaluate_sample(const lowering::TIRModule& model,
                      const std::vector<const lowering::TIREquation*>& ordered,
                      Frame inputs, const Frame& state);
bool clock_edge(const Frame& previous, const Frame& current, const std::string& clock, bool falling);
bool predicate_true(const lowering::TypedExpression& predicate, const Frame& frame);
std::string disable_reset_marker(const lowering::TIRModule& model, const lowering::TIRProperty& property);
Frame advance_state(const lowering::TIRModule& model, const Frame& sample,
                    const Frame* previous = nullptr);
bool post_clock_predicate_true(const lowering::TIRModule& model,
                               const lowering::TypedExpression& predicate, const Frame& sample);
Frame evaluate_combinational(const lowering::TIRModule& model, Frame inputs);

} // namespace q3a::four_state
