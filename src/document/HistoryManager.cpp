#include "document/HistoryManager.h"

namespace yh::doc {

HistoryManager::HistoryManager(QObject* parent)
    : QObject(parent)
{
}

void HistoryManager::push(std::unique_ptr<ICommand> command)
{
    if (!command) {
        return;
    }

    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    if (m_currentIndex < m_commands.size()) {
        m_commands.erase(
            m_commands.begin() + static_cast<std::ptrdiff_t>(m_currentIndex),
            m_commands.end());
        if (m_cleanIndex > static_cast<int>(m_currentIndex)) {
            m_cleanIndex = -1;
        }
    }

    command->redo();
    m_commands.push_back(std::move(command));
    m_currentIndex = m_commands.size();

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void HistoryManager::undo()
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

void HistoryManager::redo()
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

void HistoryManager::clear()
{
    const bool prevUndo = canUndo();
    const bool prevRedo = canRedo();
    const bool prevClean = isClean();

    m_commands.clear();
    m_currentIndex = 0;
    m_cleanIndex = 0;

    emitStateChanges(prevUndo, prevRedo, prevClean);
}

void HistoryManager::setClean()
{
    const bool prevClean = isClean();
    m_cleanIndex = static_cast<int>(m_currentIndex);
    if (prevClean != isClean()) {
        emit cleanChanged(isClean());
    }
}

QString HistoryManager::undoText() const
{
    return canUndo() ? m_commands[m_currentIndex - 1]->text() : QString();
}

QString HistoryManager::redoText() const
{
    return canRedo() ? m_commands[m_currentIndex]->text() : QString();
}

void HistoryManager::emitStateChanges(bool prevUndo, bool prevRedo, bool prevClean)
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

} // namespace yh::doc
