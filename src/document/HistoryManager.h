#pragma once

#include <QObject>
#include <QString>

#include <memory>
#include <vector>

namespace yh::doc {

class ICommand {
public:
    virtual ~ICommand() = default;
    virtual QString text() const = 0;
    virtual void redo() = 0;
    virtual void undo() = 0;
};

// 原子命令历史栈：自动维护 Undo/Redo 状态与文档未保存脏标记 (*)
class HistoryManager : public QObject {
    Q_OBJECT

public:
    explicit HistoryManager(QObject* parent = nullptr);

    void push(std::unique_ptr<ICommand> command);
    bool canUndo() const noexcept { return m_currentIndex > 0; }
    bool canRedo() const noexcept { return m_currentIndex < m_commands.size(); }

    void undo();
    void redo();
    void clear();

    bool isClean() const noexcept { return static_cast<int>(m_currentIndex) == m_cleanIndex; }
    void setClean();

    QString undoText() const;
    QString redoText() const;
    std::size_t count() const noexcept { return m_commands.size(); }

signals:
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);
    void cleanChanged(bool clean);
    void indexChanged();

private:
    void emitStateChanges(bool prevUndo, bool prevRedo, bool prevClean);

    std::vector<std::unique_ptr<ICommand>> m_commands;
    std::size_t m_currentIndex = 0;
    int m_cleanIndex = 0;
};

} // namespace yh::doc
