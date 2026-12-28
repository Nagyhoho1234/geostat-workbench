#include "toolbox/toolbox_page.hpp"

#include "gw/gslib/operation.hpp"
#include "gw/ui/shell/session.hpp"
#include "toolbox/toolbox_panel.hpp"

#include <QHBoxLayout>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSplitter>
#include <QStackedWidget>

#include <algorithm>
#include <vector>

namespace gw::ui {

namespace {
// Review UI L4: a schema field holding a horizontal angle (azm, ang1, sang1, angle, ...).
bool isAngleField(const ParameterField& f) {
    static const QRegularExpression re(QStringLiteral("^(s?ang[0-9]?|azm|azi|angle[0-9]?)$"));
    return re.match(f.name).hasMatch();
}
bool hasAngleFields(const QVector<SequenceEntry>& seq) {
    for (const auto& e : seq) {
        if (std::any_of(e.itemFields.begin(), e.itemFields.end(), isAngleField)) return true;
        if (hasAngleFields(e.itemSequence)) return true;
    }
    return false;
}
bool hasAngleFields(const ProgramSchema& s) {
    return std::any_of(s.fields.begin(), s.fields.end(), isAngleField) || hasAngleFields(s.sequence);
}
}  // namespace

ToolboxPage::ToolboxPage(Session* session, QWidget* parent, gslib::GslibEnvironment env,
                         std::filesystem::path schemas_dir)
    : QWidget(parent), session_(session), env_(std::move(env)) {
    setObjectName(QStringLiteral("gslibToolboxPage"));
    binder_ = std::make_unique<GslibBinder>(std::move(schemas_dir));

    auto* split = new QSplitter(Qt::Horizontal, this);
    list_ = new QListWidget(split);
    list_->setObjectName(QStringLiteral("toolboxProgramList"));
    stack_ = new QStackedWidget(split);
    placeholder_ = new QLabel(tr("Choose a GSLIB program on the left."), stack_);
    placeholder_->setAlignment(Qt::AlignCenter);
    stack_->addWidget(placeholder_);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({180, 900});
    angleNote_ = new QLabel(tr("Angles in GSLIB forms are GSLIB azimuths (degrees clockwise from north), as "
                               "written to the .par file, whatever the project's angle setting."),
                            this);
    angleNote_->setObjectName(QStringLiteral("gslibAngleNote"));
    angleNote_->setWordWrap(true);
    angleNote_->hide();
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(angleNote_);
    lay->addWidget(split, 1);

    loadSchemas();
    connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) openProgram(item->data(Qt::UserRole).toString());
    });
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] {
        abortAll();
        dropPanels();
    });
}

ToolboxPage::~ToolboxPage() {
    abortAll();
    dropPanels();
}

void ToolboxPage::abortAll() {
    for (auto& [name, r] : runners_) r->abortAndWait();
}

GslibRunner* ToolboxPage::runner(const QString& program) const {
    auto it = runners_.find(program);
    return it == runners_.end() ? nullptr : it->second.get();
}

void ToolboxPage::loadSchemas() {
    struct Entry {
        QString program, title;
    };
    std::vector<Entry> entries;
    for (const auto& path : gslib::list_operation_files(binder_->schemasDir())) {
        auto op = gslib::load_operation(path);
        if (!op || op->backend != gslib::Backend::Gslib) continue;
        const QString program = op->schema.program;
        if (program.isEmpty() || schemas_.contains(program)) continue;
        schemas_.emplace(program, op->schema);
        entries.push_back({program, op->schema.title.isEmpty() ? program : op->schema.title});
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.program.compare(b.program, Qt::CaseInsensitive) < 0; });
    for (const auto& e : entries) {
        auto* item = new QListWidgetItem(e.program == e.title ? e.program : QStringLiteral("%1 — %2").arg(e.program, e.title),
                                         list_);
        item->setData(Qt::UserRole, e.program);
    }
}

QStringList ToolboxPage::programs() const {
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) out << list_->item(i)->data(Qt::UserRole).toString();
    return out;
}

ToolboxPanel* ToolboxPage::panel(const QString& program) const {
    auto it = panels_.find(program);
    return it == panels_.end() ? nullptr : it->second;
}

ToolboxPanel* ToolboxPage::currentPanel() const { return qobject_cast<ToolboxPanel*>(stack_->currentWidget()); }

ToolboxPanel* ToolboxPage::openProgram(const QString& program) {
    auto sit = schemas_.find(program);
    if (sit == schemas_.end()) return nullptr;
    ToolboxPanel* p = panel(program);
    if (!p) {
        Project& project = session_->project();
        auto& runner = runners_[program];
        if (!runner) runner = std::make_unique<GslibRunner>(*binder_, env_);
        p = new ToolboxPanel(sit->second, project, *binder_, *runner, stack_);
        p->setObjectName(QStringLiteral("toolboxPanel_%1").arg(program));
        // The program's most recent parameter set (overrides survive save/reopen).
        const std::string op_id = "gslib." + program.toStdString();
        std::optional<ObjectId> last;
        for (const ObjectId& id : project.list(ObjectKind::ParameterSet))
            if (const auto* ps = project.get(Ref<ParameterSet>{id}); ps && ps->operation == op_id) last = id;
        if (last) p->setParameterSet(*last);
        connect(p, &ToolboxPanel::openRequested, this, &ToolboxPage::openRequested);
        connect(p, &ToolboxPanel::resultsReady, this, &ToolboxPage::resultsReady);
        connect(p, &ToolboxPanel::runStarted, this, &ToolboxPage::runStarted);
        stack_->addWidget(p);
        panels_.emplace(program, p);
    }
    stack_->setCurrentWidget(p);
    angleNote_->setVisible(hasAngleFields(sit->second));
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->data(Qt::UserRole).toString() == program && list_->currentRow() != i) {
            QSignalBlocker block(list_);
            list_->setCurrentRow(i);
        }
    return p;
}

void ToolboxPage::dropPanels() {
    for (auto& [name, p] : panels_) {
        stack_->removeWidget(p);
        delete p;
    }
    panels_.clear();
    stack_->setCurrentWidget(placeholder_);
}

}  // namespace gw::ui
