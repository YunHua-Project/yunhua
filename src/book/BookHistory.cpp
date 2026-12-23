#include "book/BookHistory.h"

namespace yh::book {

BookHistory::BookHistory(QObject* parent)
    : QObject(parent)
{
}

void BookHistory::push(std::unique_ptr<IBookCommand> command)
{
    if (!command) {
        return;
    }

    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    if (m_currentIndex < m_commands.size()) {
        m_commands.erase(m_commands.begin() + static_cast<std::ptrdiff_t>(m_currentIndex), m_commands.end());
        if (m_cleanIndex > static_cast<int>(m_currentIndex)) {
            m_cleanIndex = -1;
        }
    }

    command->redo();
    m_commands.push_back(std::move(command));
    m_currentIndex = m_commands.size();

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void BookHistory::undo()
{
    if (!canUndo()) {
        return;
    }
    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    --m_currentIndex;
    m_commands[m_currentIndex]->undo();

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void BookHistory::redo()
{
    if (!canRedo()) {
        return;
    }
    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    m_commands[m_currentIndex]->redo();
    ++m_currentIndex;

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void BookHistory::clear()
{
    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    m_commands.clear();
    m_currentIndex = 0;
    m_cleanIndex = 0;

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void BookHistory::setClean()
{
    const bool prevClean = isClean();
    m_cleanIndex = static_cast<int>(m_currentIndex);
    if (prevClean != isClean()) {
        emit cleanChanged(isClean());
    }
}

QString BookHistory::undoText() const
{
    if (!canUndo()) {
        return {};
    }
    return m_commands[m_currentIndex - 1]->text();
}

QString BookHistory::redoText() const
{
    if (!canRedo()) {
        return {};
    }
    return m_commands[m_currentIndex]->text();
}

void BookHistory::emitStateChanges(bool prevUndo, bool prevRedo, bool prevClean)
{
    if (prevUndo != canUndo()) {
        emit canUndoChanged(canUndo());
    }
    if (prevRedo != canRedo()) {
        emit canRedoChanged(canRedo());
    }
    if (prevClean != isClean()) {
        emit cleanChanged(isClean());
    }
    emit indexChanged();
}

} // namespace yh::book
