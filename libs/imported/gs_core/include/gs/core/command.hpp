#pragma once
// =============================================================================
//  gs_core/command.hpp — ICommand: transactional Undo/Redo command contract
//  shared by the SceneGraph, the Grid Editor and property edits
//  (Doc 02 §2.5). ZERO heavy dependencies; C++20 standard library only.
//
//  All document mutations flow through this interface so that every edit is
//  undoable and mergeable (e.g. consecutive slider/brush strokes).
// =============================================================================

#include <gs/core/types.hpp>

#include <cstdint>
#include <string>

namespace gs::core {

using ObjectId = uint64_t;

class ICommand {
public:
    virtual ~ICommand() = default;

    // Human-readable label shown in the Undo/Redo menu entries.
    [[nodiscard]] virtual std::string label() const = 0;

    // Applies the command. On failure the command must leave the document
    // unchanged and return an Error (e.g. ErrorCode::LayerIncompatible).
    virtual Result<void> execute() = 0;

    // Reverts the effect of execute(). Called in strict LIFO order.
    virtual Result<void> undo() = 0;

    // Returns true when 'next' can be folded into this command (executed
    // after this one) to form a single Undo/Redo entry.
    [[nodiscard]] virtual bool can_merge_with(const ICommand&) const { return false; }

    // Absorbs 'next' into this command. Only called when
    // can_merge_with(next) returned true immediately before; 'next' is then
    // discarded by the CommandStack.
    virtual void merge_from(ICommand&) {}
};

} // namespace gs::core
