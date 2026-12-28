#include "gw/ui/shell/project_tree.hpp"

#include "gw/ui/shell/session.hpp"

#include <QApplication>
#include <QBrush>
#include <QFont>
#include <QHeaderView>
#include <QMenu>
#include <QStyle>
#include <QTreeView>
#include <QVBoxLayout>

#include <array>

namespace gw::ui {

namespace {

// Group order in the tree (inputs first, then derived objects, then the run log).
constexpr std::array kGroupOrder = {
    ObjectKind::Dataset,        ObjectKind::TransformTable,    ObjectKind::DeclusterResult,
    ObjectKind::ExperimentalVariogram, ObjectKind::VariogramMap, ObjectKind::VariogramModel,
    ObjectKind::IndicatorModelSet, ObjectKind::CoregionalizationModel, ObjectKind::GridDef,
    ObjectKind::Grid,           ObjectKind::GridStack,         ObjectKind::CrossValidation,
    ObjectKind::ReproductionCheck, ObjectKind::ParameterSet,   ObjectKind::RunRecord,
};

// Internal ids: groups use (group index + 1) << 32 | 0xffffffff; objects use the
// group index + 1 in the high half and the row in the low half.
constexpr quintptr kGroupMarker = 0xffffffffu;

quintptr makeInternal(std::size_t group, quintptr row) {
    return (static_cast<quintptr>(group + 1) << 32) | row;
}
std::size_t groupOf(quintptr internal) { return static_cast<std::size_t>((internal >> 32) - 1); }
bool isGroup(quintptr internal) { return (internal & 0xffffffffu) == kGroupMarker; }

bool isActive(const Project& p, ObjectId id) {
    const ActiveSelection& a = p.active();
    return (a.dataset && a.dataset->id == id) || (a.model && a.model->id == id) ||
           (a.indicator_models && a.indicator_models->id == id) ||
           (a.coregionalization && a.coregionalization->id == id) || (a.grid && a.grid->id == id) ||
           (a.transform && a.transform->id == id);
}

}  // namespace

// ---- model ------------------------------------------------------------------------------------

ProjectTreeModel::ProjectTreeModel(Session* session, QObject* parent)
    : QAbstractItemModel(parent), session_(session) {
    connect(session_->events(), &ProjectEvents::changed, this, &ProjectTreeModel::rebuild);
    connect(session_, &Session::projectReplaced, this, &ProjectTreeModel::rebuild);
    rebuild();
}

void ProjectTreeModel::rebuild() {
    beginResetModel();
    groups_.clear();
    const Project& p = session_->project();
    for (ObjectKind k : kGroupOrder) {
        auto ids = p.list(k);
        if (!ids.empty()) groups_.push_back(Group{k, std::move(ids)});
    }
    endResetModel();
}

QModelIndex ProjectTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (row < 0 || column != 0) return {};
    if (!parent.isValid()) {
        if (static_cast<std::size_t>(row) >= groups_.size()) return {};
        return createIndex(row, column, makeInternal(static_cast<std::size_t>(row), kGroupMarker));
    }
    if (!isGroup(parent.internalId())) return {};
    const std::size_t g = groupOf(parent.internalId());
    if (g >= groups_.size() || static_cast<std::size_t>(row) >= groups_[g].objects.size()) return {};
    return createIndex(row, column, makeInternal(g, static_cast<quintptr>(row)));
}

QModelIndex ProjectTreeModel::parent(const QModelIndex& child) const {
    if (!child.isValid() || isGroup(child.internalId())) return {};
    const std::size_t g = groupOf(child.internalId());
    return createIndex(static_cast<int>(g), 0, makeInternal(g, kGroupMarker));
}

int ProjectTreeModel::rowCount(const QModelIndex& parent) const {
    if (!parent.isValid()) return static_cast<int>(groups_.size());
    if (!isGroup(parent.internalId())) return 0;
    const std::size_t g = groupOf(parent.internalId());
    return g < groups_.size() ? static_cast<int>(groups_[g].objects.size()) : 0;
}

int ProjectTreeModel::columnCount(const QModelIndex&) const { return 1; }

std::optional<ObjectId> ProjectTreeModel::objectAt(const QModelIndex& index) const {
    if (!index.isValid() || isGroup(index.internalId())) return std::nullopt;
    const std::size_t g = groupOf(index.internalId());
    const auto row = static_cast<std::size_t>(index.row());
    if (g >= groups_.size() || row >= groups_[g].objects.size()) return std::nullopt;
    return groups_[g].objects[row];
}

QModelIndex ProjectTreeModel::indexOf(ObjectId id) const {
    for (std::size_t g = 0; g < groups_.size(); ++g)
        for (std::size_t r = 0; r < groups_[g].objects.size(); ++r)
            if (groups_[g].objects[r] == id)
                return createIndex(static_cast<int>(r), 0, makeInternal(g, static_cast<quintptr>(r)));
    return {};
}

QVariant ProjectTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const Project& p = session_->project();
    if (isGroup(index.internalId())) {
        const std::size_t g = groupOf(index.internalId());
        if (g >= groups_.size()) return {};
        switch (role) {
            case Qt::DisplayRole:
                return QStringLiteral("%1 (%2)").arg(kindGroupLabel(groups_[g].kind)).arg(groups_[g].objects.size());
            case KindRole: return static_cast<int>(groups_[g].kind);
            case Qt::FontRole: {
                QFont f;
                f.setItalic(true);
                return f;
            }
            default: return {};
        }
    }
    const auto id = objectAt(index);
    if (!id) return {};
    const bool stale = p.is_stale(*id);
    switch (role) {
        case Qt::DisplayRole: {
            QString text = qstr(p.name_of(*id));
            if (text.isEmpty()) text = kindLabel(groups_[groupOf(index.internalId())].kind);
            if (stale) text += QStringLiteral("  (stale)");
            return text;
        }
        case Qt::EditRole: return qstr(p.name_of(*id));
        case Qt::ToolTipRole: {
            QString tip = QStringLiteral("%1 \u2014 revision %2")
                              .arg(kindLabel(groups_[groupOf(index.internalId())].kind))
                              .arg(p.revision_of(*id));
            if (stale) {
                tip += QStringLiteral("\nStale: inputs changed since it was built:");
                for (const Dependency& d : p.dependencies_of(*id)) {
                    if (!p.contains(d.id))
                        tip += QStringLiteral("\n  \u2022 (removed object)");
                    else if (p.is_dependency_stale(d))
                        tip += QStringLiteral("\n  \u2022 %1%4: rev %2 \u2192 %3")
                                   .arg(qstr(p.name_of(d.id)))
                                   .arg(d.rev)
                                   .arg(p.revision_of(d.id))
                                   .arg(d.part.empty() ? QString() : QStringLiteral(" [%1]").arg(qstr(d.part)));
                }
            }
            return tip;
        }
        case Qt::DecorationRole:
            if (stale) return QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
            return {};
        case Qt::ForegroundRole:
            if (stale) return QBrush(QColor(0xc0, 0x60, 0x00));
            return {};
        case Qt::FontRole:
            if (isActive(p, *id)) {
                QFont f;
                f.setBold(true);
                return f;
            }
            return {};
        case ObjectIdRole: return idString(*id);
        case KindRole: return static_cast<int>(groups_[groupOf(index.internalId())].kind);
        case StaleRole: return stale;
        case RevisionRole: return static_cast<qulonglong>(p.revision_of(*id));
        case ActiveRole: return isActive(p, *id);
        default: return {};
    }
}

bool ProjectTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (role != Qt::EditRole) return false;
    const auto id = objectAt(index);
    if (!id) return false;
    const QString name = value.toString().trimmed();
    if (name.isEmpty() || name == qstr(session_->project().name_of(*id))) return false;
    return session_->execute(rename_object(session_->project(), *id, stdstr(name)));
}

Qt::ItemFlags ProjectTreeModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (const auto id = objectAt(index); id && session_->project().info(*id)->kind != ObjectKind::RunRecord)
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant ProjectTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (section == 0 && orientation == Qt::Horizontal && role == Qt::DisplayRole)
        return QStringLiteral("Project");
    return {};
}

// ---- widget -----------------------------------------------------------------------------------

ProjectTreeWidget::ProjectTreeWidget(Session* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    model_ = new ProjectTreeModel(session_, this);
    view_ = new QTreeView(this);
    view_->setObjectName(QStringLiteral("projectTreeView"));
    view_->setModel(model_);
    view_->setHeaderHidden(true);
    view_->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->expandAll();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(view_);

    connect(model_, &QAbstractItemModel::modelAboutToBeReset, this, &ProjectTreeWidget::beforeRebuild);
    connect(model_, &QAbstractItemModel::modelReset, this, &ProjectTreeWidget::afterRebuild);
    connect(view_, &QWidget::customContextMenuRequested, this, &ProjectTreeWidget::showContextMenu);
    connect(view_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current) {
                if (auto id = model_->objectAt(current)) emit objectSelected(*id);
            });
    connect(view_, &QTreeView::activated, this, [this](const QModelIndex& index) {
        if (auto id = model_->objectAt(index)) emit objectActivated(*id);
    });
}

std::optional<ObjectId> ProjectTreeWidget::selectedObject() const {
    return model_->objectAt(view_->currentIndex());
}

void ProjectTreeWidget::selectObject(ObjectId id) {
    const QModelIndex idx = model_->indexOf(id);
    if (idx.isValid()) view_->setCurrentIndex(idx);
}

void ProjectTreeWidget::beforeRebuild() { pendingSelection_ = selectedObject(); }

void ProjectTreeWidget::afterRebuild() {
    view_->expandAll();
    if (pendingSelection_) {
        const QModelIndex idx = model_->indexOf(*pendingSelection_);
        if (idx.isValid()) {
            QSignalBlocker block(view_->selectionModel());
            view_->setCurrentIndex(idx);
        }
    }
    pendingSelection_.reset();
}

bool ProjectTreeWidget::setActiveObject(ObjectId id) {
    const Project& p = session_->project();
    const auto info = p.info(id);
    if (!info) return false;
    ActiveSelection a = p.active();
    switch (info->kind) {
        case ObjectKind::Dataset:
            if (!a.dataset || a.dataset->id != id) {
                a.variables.clear();
                a.weight_set.reset();
            }
            a.dataset = Ref<Dataset>{id};
            break;
        case ObjectKind::VariogramModel: a.model = Ref<VariogramModel>{id}; break;
        case ObjectKind::IndicatorModelSet: a.indicator_models = Ref<IndicatorModelSet>{id}; break;
        case ObjectKind::CoregionalizationModel: a.coregionalization = Ref<CoregionalizationModel>{id}; break;
        case ObjectKind::GridDef: a.grid = Ref<GridDef>{id}; break;
        case ObjectKind::TransformTable: a.transform = Ref<TransformTable>{id}; break;
        default: return false;
    }
    session_->setActive(std::move(a));
    return true;
}

bool ProjectTreeWidget::deleteObject(ObjectId id) {
    return session_->execute(remove_object(session_->project(), id));
}

void ProjectTreeWidget::addContextMenuHook(ContextMenuHook hook) {
    if (hook) hooks_.push_back(std::move(hook));
}

void ProjectTreeWidget::populateContextMenu(QMenu& menu, ObjectId id) {
    const auto info = session_->project().info(id);
    if (!info) return;
    const auto kind = info->kind;
    if (kind == ObjectKind::Dataset || kind == ObjectKind::VariogramModel || kind == ObjectKind::IndicatorModelSet ||
        kind == ObjectKind::CoregionalizationModel || kind == ObjectKind::GridDef ||
        kind == ObjectKind::TransformTable)
        connect(menu.addAction(QStringLiteral("Set active")), &QAction::triggered, this,
                [this, id] { setActiveObject(id); });
    connect(menu.addAction(QStringLiteral("Open")), &QAction::triggered, this, [this, id] { emit objectActivated(id); });
    // I2: every object with a chart (datasets, grids, variograms, maps, …) opens as a chart view.
    if (kind != ObjectKind::RunRecord && kind != ObjectKind::ParameterSet)
        connect(menu.addAction(QStringLiteral("Open chart view")), &QAction::triggered, this,
                [this, id] { emit chartRequested(id); });
    if (kind != ObjectKind::RunRecord) {
        connect(menu.addAction(QStringLiteral("Rename")), &QAction::triggered, this, [this, id] {
            const QModelIndex idx = model_->indexOf(id);
            if (idx.isValid()) view_->edit(idx);
        });
    }
    // I3: entries of other panels (hooks), then Delete last.
    if (!hooks_.empty()) {
        QAction* sep = menu.addSeparator();
        const int before = static_cast<int>(menu.actions().size());
        for (const auto& hook : hooks_) hook(menu, id, kind);
        if (static_cast<int>(menu.actions().size()) == before) menu.removeAction(sep);
    }
    if (kind != ObjectKind::RunRecord) {
        menu.addSeparator();
        connect(menu.addAction(QStringLiteral("Delete")), &QAction::triggered, this, [this, id] { deleteObject(id); });
    }
}

void ProjectTreeWidget::showContextMenu(const QPoint& pos) {
    const QModelIndex idx = view_->indexAt(pos);
    const auto id = model_->objectAt(idx);
    if (!id) return;
    QMenu menu(this);
    populateContextMenu(menu, *id);
    menu.exec(view_->viewport()->mapToGlobal(pos));
}

}  // namespace gw::ui
