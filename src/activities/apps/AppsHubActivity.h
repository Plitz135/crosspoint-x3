#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Slim, CrossPoint-native launcher for community apps ("Tools & Games").
//
// Hierarchy: categories (Games / Tools) -> entries -> optional sub-entries.
// Recon / Offense / Defense nest under Tools; Offense opens as a flat list
// (no tile grid) behind the usual disclaimer gate.
//
// Navigation goes through ButtonNavigator (logical NavNext/NavPrevious, which
// MappedInputManager::mapButton resolves per orientation) — exactly like the
// native UiListActivity lists, so every front/side button that navigates the
// stock lists navigates here too.
class AppsHubActivity final : public Activity {
 public:
  AppsHubActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AppsHub", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct AppEntry {
    const char* name;
    const char* desc;
    std::function<std::unique_ptr<Activity>(GfxRenderer&, MappedInputManager&)> factory;
    std::vector<AppEntry> subEntries;  // non-empty => Confirm opens the sub-list
    bool needsDisclaimer = false;      // gate the sub-list behind the disclaimer
  };
  struct Category {
    const char* name;
    std::vector<AppEntry> entries;
  };

  enum Level { CATEGORIES, ENTRIES, SUBENTRIES, DISCLAIMER };

  Level level = CATEGORIES;
  int selCategory = 0;
  int selEntry = 0;
  int selSub = 0;
  std::vector<Category> categories;
  ButtonNavigator buttonNavigator;

  void buildCategories();
  void moveSelection(int delta);
  void activateSelection();
  void backUp();
  int currentTotal() const;

  const std::vector<AppEntry>* currentEntries() const;
  const std::vector<AppEntry>* currentSubEntries() const;

  int visibleRows() const;
  void drawListPage(int firstRow, int total) const;
  static int countLeaves(const std::vector<AppEntry>& entries);
};