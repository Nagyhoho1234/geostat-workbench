#pragma once
// =============================================================================
//  gw/ui/shell/project_tree.hpp — project tree (objects grouped by kind)
// =============================================================================
//  ProjectTreeModel: two levels, one group row per object kind that has
//  objects, one row per object. Stale objects carry a warning icon, an orange
//  "(stale)" suffix and a tooltip naming the dependencies that moved on.
//  Active dataset/model are shown in bold. Editing a name renames the object
//  through an undoable command. The model rebuilds on every project batch.
//
//  ProjectTreeWidget: the dock content (tree view + context menu: set active,
//  rename, delete). Keeps selection and expansion across rebuilds.
//  I3: other panels add entries to the context menu through
//  addContextMenuHook() (e.g. the Analysis tools: Krige…, Simulate…, Check
//  reproduction…, Postsim…, 3D view); populateContextMenu() builds the menu
//  of an object without showing it (used by showContextMenu and tests).
// =============================================================================

#include "gw/ui/shell/qt_types.hpp"

#include <QAbstractItemModel>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QMenu;
class QTreeView;

namespace gw::ui {

class Session;

class ProjectTreeModel : public QAbstractItemModel {
    Q_OBJECT

public:
    enum Roles {
        ObjectIdRole = Qt::UserRole + 1,  // QString (empty on group rows)
        KindRole,                         // int(ObjectKind)
        StaleRole,                        // bool
        RevisionRole,                     // qulonglong
        ActiveRole,                       // bool
    };

    explicit ProjectTreeModel(Session* session, QObject* parent = nullptr);

    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    [[nodiscard]] QModelIndex indexOf(ObjectId id) const;
    [[nodiscard]] std::optional<ObjectId> objectAt(const QModelIndex& index) const;

public slots:
    void rebuild();

private:
    struct Group {
        ObjectKind kind;
        std::vector<ObjectId> objects;
    };
    Session* session_;
    std::vector<Group> groups_;
};

class ProjectTreeWidget : public QWidget {
    Q_OBJECT

public:
    explicit ProjectTreeWidget(Session* session, QWidget* parent = nullptr);

    [[nodiscard]] ProjectTreeModel* model() const noexcept { return model_; }
    [[nodiscard]] QTreeView* view() const noexcept { return view_; }
    [[nodiscard]] std::optional<ObjectId> selectedObject() const;
    void selectObject(ObjectId id);

    // Context-menu actions, callable directly.
    bool setActiveObject(ObjectId id);
    bool deleteObject(ObjectId id);

    // I3: a hook appends actions for an object (kind given) to its context
    // menu; actions are connected by the hook (the menu owns them). Hooks run
    // in the order added, after the built-in entries and a separator.
    using ContextMenuHook = std::function<void(QMenu& menu, gw::ObjectId id, gw::ObjectKind kind)>;
    void addContextMenuHook(ContextMenuHook hook);
    // Fills `menu` with the entries of the object's context menu (built-in + hooks).
    void populateContextMenu(QMenu& menu, ObjectId id);

signals:
    void objectSelected(gw::ObjectId id);
    void objectActivated(gw::ObjectId id);   // double-click / Enter
    void chartRequested(gw::ObjectId id);    // context menu "Open chart view" (I2)

private:
    void showContextMenu(const QPoint& pos);
    void beforeRebuild();
    void afterRebuild();

    Session* session_;
    ProjectTreeModel* model_;
    QTreeView* view_;
    std::optional<ObjectId> pendingSelection_;
    std::vector<ContextMenuHook> hooks_;
};

}  // namespace gw::ui
