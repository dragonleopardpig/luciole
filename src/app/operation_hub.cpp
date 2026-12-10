#include "app/operation_hub.h"

#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "operations/copy_receipt.h"
#include "operations/create_receipt.h"
#include "operations/history_mount.h"
#include "operations/move_receipt.h"
#include "operations/transfer_pacing.h"
#include "operations/trash_receipt.h"

#include <algorithm>
#include <glib.h>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
  bool mutating(const OperationJob& job) {
    switch (job.kind()) {
    case JobKind::Rename:
      return job.service<luciole::RenameService>().snapshot().status == luciole::RenameStatus::Renaming;
    case JobKind::Create:
      return job.service<luciole::CreateService>().snapshot().status == luciole::CreateStatus::Creating;
    case JobKind::Permission:
      return job.service<luciole::PermissionService>().snapshot().phase == luciole::PermissionPhase::Saving;
    case JobKind::BatchRename:
      return job.service<luciole::BatchRenameService>().applying();
    case JobKind::Trash:
      return job.service<luciole::TrashService>().snapshot().status == luciole::TrashStatus::Trashing
          || job.service<luciole::TrashService>().snapshot().status == luciole::TrashStatus::Restoring;
    case JobKind::EmptyTrash:
      return job.service<luciole::EmptyTrashService>().snapshot().status == luciole::EmptyTrashStatus::Emptying;
    case JobKind::Archive: {
      const auto phase = job.service<luciole::ArchiveService>().phase();
      return phase == luciole::ArchivePhase::Compressing
          || phase == luciole::ArchivePhase::Extracting
          || phase == luciole::ArchivePhase::Transferring;
    }
    case JobKind::Transfer:
    case JobKind::Restore:
      return job.running();
    }
    std::unreachable();
  }
} // namespace

OperationJob::OperationJob(luciole::JobId id, Service service) : m_id(id), m_service(std::move(service)) {}

OperationJob::~OperationJob() {
  std::visit([](auto& service) { service->setChangedCallback({}); }, m_service);
}

bool OperationJob::running() const {
  return std::visit([](const auto& service) { return service->busy(); }, m_service);
}

bool OperationJob::pending() const {
  switch (kind()) {
  case JobKind::Trash: {
    const auto& trash = service<luciole::TrashService>();
    return trash.busy() || trash.canTrash();
  }
  case JobKind::EmptyTrash:
    return service<luciole::EmptyTrashService>().pending();
  default:
    return running();
  }
}

bool OperationJob::cancellable() const {
  switch (kind()) {
  case JobKind::BatchRename:
    return service<luciole::BatchRenameService>().applying();
  case JobKind::Transfer:
    return running() && service<luciole::TransferService>().flushPhase() != luciole::TransferFlush::Final;
  case JobKind::Archive:
    return running() && service<luciole::ArchiveService>().flushPhase() != luciole::TransferFlush::Final;
  case JobKind::Trash:
  case JobKind::Restore:
  case JobKind::EmptyTrash:
    return running();
  case JobKind::Permission:
    return running() && service<luciole::PermissionService>().snapshot().phase == luciole::PermissionPhase::Saving;
  case JobKind::Create:
    return running() && service<luciole::CreateService>().snapshot().status == luciole::CreateStatus::Creating;
  default:
    return false;
  }
}

void OperationJob::cancel() {
  std::visit([](auto& service) { service->cancel(); }, m_service);
}

bool OperationJob::pausable() const {
  return kind() == JobKind::Transfer && service<luciole::TransferService>().canPause();
}

bool OperationJob::paused() const {
  return kind() == JobKind::Transfer && service<luciole::TransferService>().paused();
}

void OperationJob::pause() {
  if (pausable()) {
    service<luciole::TransferService>().pause();
  }
}

void OperationJob::resume() {
  if (paused()) {
    service<luciole::TransferService>().resume();
  }
}

std::optional<luciole::TransferConflict> OperationJob::conflict() const {
  switch (kind()) {
  case JobKind::Transfer:
    return service<luciole::TransferService>().conflict();
  case JobKind::Archive:
    return service<luciole::ArchiveService>().conflict();
  case JobKind::Restore:
    return service<luciole::RestoreService>().conflict();
  default:
    return std::nullopt;
  }
}

bool OperationJob::resolve(std::uint64_t id, luciole::TransferConflictChoice choice, bool applyToAll) {
  switch (kind()) {
  case JobKind::Transfer:
    return service<luciole::TransferService>().resolve(id, choice, applyToAll);
  case JobKind::Archive:
    return service<luciole::ArchiveService>().resolve(id, choice);
  case JobKind::Restore:
    return service<luciole::RestoreService>().resolve(id, choice);
  default:
    return false;
  }
}

OperationHub::OperationHub(const luciole::TabWorkspace& workspace) : m_workspace(workspace) {}

OperationHub::~OperationHub() {
  if (m_shutdownTimer) {
    g_source_destroy(m_shutdownTimer);
    g_source_unref(std::exchange(m_shutdownTimer, nullptr));
  }
  m_lifetime.reset();
  m_owners.clear();
  for (auto& [id, job] : m_jobs) {
    (void)id;
    std::visit([](auto& service) { service->setChangedCallback({}); }, job->m_service);
    if (auto idle = std::exchange(job->m_idle, {})) {
      idle(*job);
    }
    if (auto finished = std::exchange(job->m_finished, {})) {
      finished(*job);
    }
  }
}

void OperationHub::attach(luciole::TabId page, Owner& owner) { m_owners.insert_or_assign(page, &owner); }

void OperationHub::detach(luciole::TabId page) { m_owners.erase(page); }

OperationJob* OperationHub::find(luciole::JobId id) const {
  const auto found = m_jobs.find(id);
  return found == m_jobs.end() ? nullptr : found->second.get();
}

std::shared_ptr<OperationJob> OperationHub::add(luciole::TabId page, OperationJob::Service service, JobScope scope) {
  const auto id = ++m_next;
  auto job = std::make_shared<OperationJob>(id, std::move(service));
  if (job->kind() == JobKind::Transfer) {
    job->service<luciole::TransferService>().useOperationHistory();
  }
  std::visit(
      [this, raw = job.get()](auto& value) { value->setChangedCallback([this, raw] { changed(*raw); }); },
      job->m_service
  );
  m_routing.add(id, page, m_workspace, scope == JobScope::Follow);
  m_jobs.emplace(id, job);
  return job;
}

void OperationHub::changed(OperationJob& job) {
  if (!job.m_mutationStarted && mutating(job)) {
    job.m_mutationStarted = true;
    job.m_activityStarted = true;
    if (job.historyReplay() == HistoryReplay::None) {
      // A background job can start while a replay is settling. The overlapping result cannot safely stay armed.
      const auto replay = std::ranges::find_if(m_jobs, [this](const auto& item) {
        return item.second->m_mutationStarted
            && item.second->m_historyGeneration == m_historyGeneration
            && item.second->historyReplay() != HistoryReplay::None;
      });
      if (replay != m_jobs.end() && replay->second->historyReplay() == HistoryReplay::Undo && !m_undo.empty()) {
        m_undo.pop_back();
      }
      m_redo.clear();
    }
    job.m_historyGeneration = ++m_historyGeneration;
  }
  bool finished = false;
  if (job.running()) {
    std::erase_if(m_finishedActivities, [&](const auto& item) { return item.id == job.id(); });
    job.m_running = true;
    job.m_ran = true;
    job.m_resultTaken = false;
  } else if (std::exchange(job.m_running, false)) {
    finished = true;
    if (job.m_mutationStarted
        && (job.kind() == JobKind::Rename
            || job.kind() == JobKind::BatchRename
            || job.kind() == JobKind::Create
            || job.kind() == JobKind::Transfer
            || job.kind() == JobKind::Trash)) {
      recordHistory(job);
    }
    job.m_mutationStarted = false;
    if (auto activity = jobActivity(job, true); activity && activity->finished) {
      std::erase_if(m_finishedActivities, [&](const auto& item) { return item.id == job.id(); });
      m_finishedActivities.push_front(std::move(*activity));
      while (m_finishedActivities.size() > 12) {
        m_finishedActivities.pop_back();
      }
    }
    if (auto idle = std::exchange(job.m_idle, {})) {
      idle(job);
    }
  }
  notify(m_routing.owner(job.id()), job);
  notifyActivity();
  if (finished && job.kind() == JobKind::Transfer) {
    for (const auto& [page, owner] : m_owners) {
      (void)page;
      owner->transfersFinished(job.service<luciole::TransferService>().results());
    }
  }
  if (finished && job.kind() == JobKind::Restore) {
    const auto effects = job.service<luciole::RestoreService>().transferResults();
    for (const auto& [page, owner] : m_owners) {
      if (page != m_routing.owner(job.id())) {
        owner->transfersFinished(effects);
      }
    }
  }
}

void OperationHub::notify(luciole::TabId page, OperationJob& job) {
  if (const auto found = m_owners.find(page); found != m_owners.end()) {
    found->second->jobChanged(job);
  }
}

bool OperationHub::retained(const OperationJob& job) const {
  if (job.kind() != JobKind::Transfer || !job.ran()) {
    return false;
  }
  return newest(
             m_routing.owner(job.id()),
             [](const OperationJob& other) { return other.kind() == JobKind::Transfer && other.ran(); }
         )
      == &job;
}

void OperationHub::update(std::optional<luciole::WindowId> preferred) {
  for (auto& error : luciole::CopyReceipt::takeCleanupErrors()) {
    luciole::JobActivity activity;
    activity.id = ++m_next;
    activity.title = i18n::tr("jobs.hub.discard-undo");
    activity.summary = i18n::tr("jobs.hub.retained-item");
    activity.state = luciole::ActivityState::Failed;
    activity.finished = true;
    activity.report = std::make_shared<const std::string>(std::move(error.message));
    m_finishedActivities.push_front(std::move(activity));
    while (m_finishedActivities.size() > 12) {
      m_finishedActivities.pop_back();
    }
    notifyActivity();
  }
  for (auto& error : luciole::transfer::takeCleanupErrors()) {
    luciole::JobActivity activity;
    activity.id = ++m_next;
    activity.title = i18n::tr("jobs.hub.cleanup-transfer");
    activity.summary = i18n::tr("jobs.hub.temporary-folder");
    activity.state = luciole::ActivityState::Failed;
    activity.finished = true;
    activity.report = std::make_shared<const std::string>(std::move(error.message));
    m_finishedActivities.push_front(std::move(activity));
    while (m_finishedActivities.size() > 12) {
      m_finishedActivities.pop_back();
    }
    notifyActivity();
  }
  for (const auto& move : m_routing.update(m_workspace, preferred)) {
    const auto found = m_jobs.find(move.job);
    if (found == m_jobs.end()) {
      continue;
    }
    const auto job = found->second;
    if (move.to) {
      notify(move.to, *job);
    } else if (!m_routing.following(move.job)) {
      job->cancel();
    }
  }
  std::vector<std::shared_ptr<OperationJob>> prepared;
  for (const auto& [id, job] : m_jobs) {
    if (job->kind() == JobKind::Trash && m_routing.following(id) && job->service<luciole::TrashService>().canTrash()) {
      prepared.push_back(job);
    }
  }
  for (const auto& job : prepared) {
    (void)job->service<luciole::TrashService>().trash();
  }
  std::vector<std::shared_ptr<OperationJob>> finished;
  for (const auto& [id, job] : m_jobs) {
    (void)id;
    if (!job->pending() && job->m_finished) {
      finished.push_back(job);
    }
  }
  for (const auto& job : finished) {
    if (auto callback = std::exchange(job->m_finished, {})) {
      callback(*job);
    }
  }
  const auto removed = std::erase_if(m_jobs, [this](const auto& item) {
    const auto& job = *item.second;
    if (item.second.use_count() > 1 || job.pending() || retained(job)) {
      return false;
    }
    m_routing.remove(item.first);
    return true;
  });
  if (removed) {
    notifyActivity();
  }
}

void OperationHub::leaveDrive(const luciole::Location& root) {
  for (const auto& [page, owner] : m_owners) {
    (void)page;
    owner->leaveDrive(root);
  }
}

void OperationHub::prepareDriveRemoval(
    const luciole::Location& root, std::function<void(std::optional<luciole::FileError>)> done
) {
  // Never inspect mutable replay state or discard proofs while work is running or an editor is prepared.
  if (std::ranges::any_of(m_jobs, [](const auto& item) {
        const OperationJob& job = *item.second;
        if (job.pending()) {
          return true;
        }
        switch (job.kind()) {
        case JobKind::Create:
          return job.service<luciole::CreateService>().canCreate();
        case JobKind::Rename:
          return job.service<luciole::RenameService>().canRename();
        case JobKind::BatchRename:
          return job.service<luciole::BatchRenameService>().snapshot().phase == luciole::BatchRenamePhase::Ready;
        default:
          return false;
        }
      })) {
    done(std::nullopt);
    return;
  }
  ++m_historyProbes;
  luciole::runJob<std::vector<HistoryReceipt>>(
      [root, undo = m_undo, redo = m_redo] {
        const luciole::HistoryMount mount(root);
        std::vector<HistoryReceipt> matching;
        for (const auto* history : {&undo, &redo}) {
          for (const auto& receipt : *history) {
            const auto usesMount = std::visit(
                [&](const auto& entry) {
                  using Receipt = std::remove_const_t<typename std::decay_t<decltype(entry)>::element_type>;
                  if constexpr (std::is_same_v<Receipt, luciole::BatchRenameReceipt>) {
                    return luciole::batchRenameUsesMount(*entry, mount);
                  } else {
                    return entry->usesMount(mount);
                  }
                },
                receipt
            );
            if (usesMount) {
              matching.push_back(receipt);
            }
          }
        }
        return matching;
      },
      [this, generation = m_historyGeneration, lifetime = std::weak_ptr(m_lifetime),
       done = std::move(done)](luciole::JobResult<std::vector<HistoryReceipt>> result) {
        if (lifetime.expired()) {
          return;
        }
        --m_historyProbes;
        if (!result) {
          done(result.error());
          return;
        }
        if (generation != m_historyGeneration) {
          done(luciole::FileError{luciole::FileErrorKind::Changed, i18n::tr("jobs.hub.removal-changed")});
          return;
        }
        if (!result->empty()) {
          const auto matches = [&](const auto& entry) { return std::ranges::contains(*result, entry); };
          std::erase_if(m_undo, matches);
          std::erase_if(m_redo, matches);
          ++m_historyGeneration;
          ++m_historyRetirements;
          luciole::detail::runInThread(
              [retired = std::move(*result)] mutable { retired.clear(); },
              [this, lifetime] {
                if (!lifetime.expired()) {
                  --m_historyRetirements;
                }
              }
          );
          notifyActivity();
        }
        done(std::nullopt);
      }
  );
}

bool OperationHub::removalReady(const luciole::Location& root) const {
  return m_historyRetirements == 0
      && !luciole::CopyReceipt::cleanupPending()
      && !luciole::CreateReceipt::cleanupPending()
      && !luciole::MoveReceipt::cleanupPending()
      && !luciole::transfer::cleanupPendingOn(root)
      && std::ranges::none_of(m_owners, [&](const auto& item) { return item.second->driveReadersBusy(root); });
}

void OperationHub::shutdown(std::chrono::milliseconds cleanupTimeout) {
  if (!m_shutdownTimer && !m_shutdownTimedOut) {
    const auto ms =
        static_cast<guint>(std::clamp<std::int64_t>(cleanupTimeout.count(), 0, std::numeric_limits<guint>::max()));
    m_shutdownTimer = g_timeout_source_new(ms);
    g_source_set_callback(
        m_shutdownTimer,
        [](gpointer data) -> gboolean {
          auto* hub = static_cast<OperationHub*>(data);
          hub->m_shutdownTimedOut = true;
          g_source_unref(std::exchange(hub->m_shutdownTimer, nullptr));
          return G_SOURCE_REMOVE;
        },
        this, nullptr
    );
    g_source_attach(m_shutdownTimer, g_main_context_default());
  }
  ++m_historyGeneration;
  m_undo.clear();
  m_redo.clear();
  for (auto& [id, job] : m_jobs) {
    (void)id;
    if (job->kind() == JobKind::Archive) {
      job->service<luciole::ArchiveService>().shutdown();
    } else if (job->kind() == JobKind::Transfer) {
      job->service<luciole::TransferService>().shutdown();
    } else {
      job->cancel();
    }
  }
}

bool OperationHub::busy() const {
  return m_historyProbes != 0
      || m_historyRetirements != 0
      || luciole::CopyReceipt::cleanupPending()
      || luciole::CreateReceipt::cleanupPending()
      || luciole::MoveReceipt::cleanupPending()
      || std::ranges::any_of(m_jobs, [](const auto& item) { return item.second->running(); });
}

bool OperationHub::shutdownPending() const {
  if (busy()) {
    return true;
  }
  return luciole::transfer::cleanupPending() && !m_shutdownTimedOut;
}

bool OperationHub::historyReplayBusy() const {
  return m_historyProbes != 0 || std::ranges::any_of(m_jobs, [](const auto& item) {
           return item.second->historyReplay() != HistoryReplay::None && item.second->running();
         });
}

bool OperationHub::canUndo() const { return !m_undo.empty() && !busy(); }
bool OperationHub::canRedo() const { return !m_redo.empty() && !busy(); }

bool OperationHub::batchRenameHistory() const {
  const auto matches = [](const auto& history) {
    return !history.empty()
        && std::holds_alternative<std::shared_ptr<const luciole::BatchRenameReceipt>>(history.back());
  };
  return matches(m_undo) || matches(m_redo);
}

std::string OperationHub::historyLabel(bool redo) const {
  const auto& history = redo ? m_redo : m_undo;
  if (history.empty()) {
    return redo ? i18n::tr("common.redo") : i18n::tr("common.undo");
  }
  return std::visit(
      [redo](const auto& receipt) {
        using Receipt = std::remove_const_t<typename std::decay_t<decltype(receipt)>::element_type>;
        if constexpr (std::is_same_v<Receipt, luciole::TrashReceipt>) {
          return redo ? i18n::tr("jobs.redo.move-to-trash") : i18n::tr("jobs.undo.move-to-trash");
        } else if constexpr (std::is_same_v<Receipt, luciole::CopyReceipt>) {
          if (receipt->action() == luciole::TransferAction::Link) {
            return redo ? i18n::tr("jobs.redo.create-links") : i18n::tr("jobs.undo.create-links");
          }
          return redo ? i18n::tr("jobs.redo.copy") : i18n::tr("jobs.undo.copy");
        } else if constexpr (std::is_same_v<Receipt, luciole::MoveReceipt>) {
          return redo ? i18n::tr("jobs.redo.move") : i18n::tr("jobs.undo.move");
        } else if constexpr (std::is_same_v<Receipt, luciole::CreateReceipt>) {
          switch (receipt->kind()) {
          case luciole::CreateKind::Folder:
            return redo ? i18n::tr("jobs.redo.create-folder") : i18n::tr("jobs.undo.create-folder");
          case luciole::CreateKind::EmptyFile:
            return redo ? i18n::tr("jobs.redo.create-file") : i18n::tr("jobs.undo.create-file");
          case luciole::CreateKind::Document:
            return redo ? i18n::tr("jobs.redo.create-document") : i18n::tr("jobs.undo.create-document");
          case luciole::CreateKind::Image:
            return redo ? i18n::tr("jobs.redo.save-image") : i18n::tr("jobs.undo.save-image");
          case luciole::CreateKind::Text:
            return redo ? i18n::tr("jobs.redo.save-note") : i18n::tr("jobs.undo.save-note");
          case luciole::CreateKind::SymbolicLink:
          case luciole::CreateKind::HardLink:
            return redo ? i18n::tr("jobs.redo.create-link") : i18n::tr("jobs.undo.create-link");
          }
          std::unreachable();
        } else if constexpr (std::is_same_v<Receipt, luciole::BatchRenameReceipt>) {
          return redo ? i18n::tr("jobs.redo.batch-rename-action") : i18n::tr("jobs.undo.batch-rename-action");
        } else {
          return redo ? i18n::tr("jobs.redo.rename-action") : i18n::tr("jobs.undo.rename-action");
        }
      },
      history.back()
  );
}

bool OperationHub::replayHistory(luciole::TabId page, bool redo) {
  if (!attached(page) || !(redo ? canRedo() : canUndo())) {
    return false;
  }
  const auto with = [this, page, redo]<typename Service> {
    auto job = create<Service>(page);
    job->m_historyReplay = redo ? HistoryReplay::Redo : HistoryReplay::Undo;
    return job;
  };
  return std::visit(
      [&](auto receipt) {
        using Receipt = std::remove_const_t<typename decltype(receipt)::element_type>;
        if constexpr (std::is_same_v<Receipt, luciole::TrashReceipt>) {
          return with.template operator()<luciole::TrashService>()->service<luciole::TrashService>().replay(
              std::move(receipt)
          );
        } else if constexpr (std::is_same_v<Receipt, luciole::CopyReceipt>) {
          return with.template operator()<luciole::TransferService>()->service<luciole::TransferService>().replayCopy(
              std::move(receipt)
          );
        } else if constexpr (std::is_same_v<Receipt, luciole::MoveReceipt>) {
          return with.template operator()<luciole::TransferService>()->service<luciole::TransferService>().replay(
              std::move(receipt)
          );
        } else if constexpr (std::is_same_v<Receipt, luciole::CreateReceipt>) {
          return with.template operator()<luciole::CreateService>()->service<luciole::CreateService>().replay(
              std::move(receipt)
          );
        } else if constexpr (std::is_same_v<Receipt, luciole::BatchRenameReceipt>) {
          return with.template operator()<luciole::BatchRenameService>()->service<luciole::BatchRenameService>().replay(
              std::move(receipt)
          );
        } else {
          return with.template operator()<luciole::RenameService>()->service<luciole::RenameService>().replay(
              std::move(receipt)
          );
        }
      },
      (redo ? m_redo : m_undo).back()
  );
}

void OperationHub::settleHistory(HistoryReplay replay, HistoryReceipt receipt, bool retire, bool redo) {
  const bool ready = std::visit([](const auto& entry) { return static_cast<bool>(entry); }, receipt);
  if (replay != HistoryReplay::None && (ready || retire)) {
    auto& source = replay == HistoryReplay::Redo ? m_redo : m_undo;
    source.pop_back();
  }
  if (ready) {
    constexpr std::size_t kMaxUndoDepth = 50;
    auto& target = redo ? m_redo : m_undo;
    target.push_back(std::move(receipt));
    if (m_undo.size() + m_redo.size() > kMaxUndoDepth) {
      m_undo.pop_front();
    }
  }
}

void OperationHub::recordHistory(OperationJob& job) {
  const auto replay = job.historyReplay();
  const auto expired = [](const std::optional<luciole::FileError>& error) {
    return error
        && (error->kind == luciole::FileErrorKind::Changed
            || error->kind == luciole::FileErrorKind::Missing
            || error->kind == luciole::FileErrorKind::NotDirectory);
  };
  const auto settle = [&](HistoryReceipt receipt, bool retire, bool redo) {
    // A job finishing out of order cannot add its receipt or redirect a newer replay.
    if (job.m_historyGeneration == m_historyGeneration) {
      settleHistory(replay, std::move(receipt), retire, redo);
    }
  };
  const bool redo = replay == HistoryReplay::Undo;
  switch (job.kind()) {
  case JobKind::Trash: {
    auto& service = job.service<luciole::TrashService>();
    auto receipt = service.takeReceipt();
    const auto& snapshot = service.snapshot();
    const bool nextRedo = receipt && !receipt->undoable();
    settle(std::move(receipt), snapshot.status == luciole::TrashStatus::Finished || expired(snapshot.error), nextRedo);
    break;
  }
  case JobKind::Transfer: {
    auto& service = job.service<luciole::TransferService>();
    auto move = service.takeReceipt();
    auto copy = service.takeCopyReceipt();
    if (job.m_historyGeneration != m_historyGeneration) {
      break;
    }
    if (replay == HistoryReplay::None) {
      copy = luciole::CopyReceipt::withoutPredecessors(std::move(copy));
      move = luciole::MoveReceipt::withoutPredecessors(std::move(move));
    }
    if (copy) {
      settle(std::move(copy), false, redo);
    } else {
      settle(std::move(move), service.historyRetired(), redo);
    }
    break;
  }
  case JobKind::Create: {
    auto& service = job.service<luciole::CreateService>();
    auto receipt = service.takeReceipt();
    const auto& snapshot = service.snapshot();
    const bool succeeded = snapshot.status == luciole::CreateStatus::Succeeded;
    settle(
        succeeded ? std::move(receipt) : nullptr,
        succeeded
            || snapshot.status == luciole::CreateStatus::Partial
            || snapshot.retireHistory
            || expired(snapshot.error),
        redo
    );
    break;
  }
  case JobKind::BatchRename: {
    auto& service = job.service<luciole::BatchRenameService>();
    auto receipt = service.takeReceipt();
    const auto& snapshot = service.snapshot();
    settle(std::move(receipt), snapshot.phase == luciole::BatchRenamePhase::Finished || expired(snapshot.error), redo);
    break;
  }
  case JobKind::Rename: {
    auto& service = job.service<luciole::RenameService>();
    auto receipt = service.takeReceipt();
    const auto& snapshot = service.snapshot();
    settle(std::move(receipt), snapshot.status == luciole::RenameStatus::Succeeded || expired(snapshot.error), redo);
    break;
  }
  default:
    break;
  }
}

std::vector<luciole::JobActivity> OperationHub::activities() const {
  std::vector<luciole::JobActivity> result;
  result.reserve(m_jobs.size() + m_finishedActivities.size());
  for (const auto& [id, job] : std::views::reverse(m_jobs)) {
    (void)id;
    if (auto activity = jobActivity(*job); activity && !activity->finished) {
      result.push_back(std::move(*activity));
    }
  }
  for (const auto& item : m_finishedActivities) {
    auto activity = item;
    const auto* job = find(item.id);
    activity.canRetry = job
        && job->kind() == JobKind::Transfer
        && !job->running()
        && !historyReplayBusy()
        && !newest(owner(*job), [](const OperationJob& pending) { return pending.pending(); })
        && job->service<luciole::TransferService>().retryable() > 0;
    result.push_back(std::move(activity));
  }
  return result;
}

std::shared_ptr<const std::string> OperationHub::activityReport(luciole::JobId id) const {
  const auto found = std::ranges::find(m_finishedActivities, id, &luciole::JobActivity::id);
  if (found != m_finishedActivities.end()) {
    return found->report;
  }
  const auto* job = find(id);
  const auto activity = job ? jobActivity(*job, true) : std::nullopt;
  return activity ? activity->report : nullptr;
}

bool OperationHub::cancelActivity(luciole::JobId id) {
  auto* job = find(id);
  if (!job || !job->cancellable()) {
    return false;
  }
  job->cancel();
  return true;
}

bool OperationHub::pauseActivity(luciole::JobId id) {
  auto* job = find(id);
  if (!job || !job->pausable()) {
    return false;
  }
  job->pause();
  notifyActivity();
  return true;
}

bool OperationHub::resumeActivity(luciole::JobId id) {
  auto* job = find(id);
  if (!job || !job->paused()) {
    return false;
  }
  job->resume();
  notifyActivity();
  return true;
}

void OperationHub::clearFinishedActivities() {
  m_finishedActivities.clear();
  notifyActivity();
}

void OperationHub::notifyActivity() {
  const std::vector<std::pair<luciole::TabId, Owner*>> owners(m_owners.begin(), m_owners.end());
  for (const auto& [page, owner] : owners) {
    const auto current = m_owners.find(page);
    if (current != m_owners.end() && current->second == owner) {
      owner->activityChanged();
    }
  }
}
