#pragma once

#include <QObject>
#include <QString>

#include <cstddef>
#include <memory>
#include <vector>

namespace yh::book {

class IBookCommand {
public:
    virtual ~IBookCommand() = default;
    virtual QString text() const = 0;
    virtual void redo() = 0;
    virtual void undo() = 0;
};

// 古籍工作区独立原子历史栈（支持 Undo/Redo 与脏标记跟踪）
class BookHistory : public QObject {
    Q_OBJECT

public:
    explicit BookHistory(QObject* parent = nullptr);

    void push(std::unique_ptr<IBookCommand> command);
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

    std::vector<std::unique_ptr<IBookCommand>> m_commands;
    std::size_t m_currentIndex = 0;
    int m_cleanIndex = 0;
};

} // namespace yh::book
