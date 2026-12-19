#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Slim, CrossPoint-native launcher for community apps ("Tools & Games").
// Two levels: category list -> app list -> launch via startActivityForResult.
// Replaces the old Biscuit tile framework without its settings/theme baggage.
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
  };
  struct Category {
    const char* name;
    std::vector<AppEntry> entries;
    // Optional: category opens this activity directly (skips the entry list),
    // e.g. Offense -> OffenseMenuActivity with its phase grid + disclaimer.
    std::function<std::unique_ptr<Activity>(GfxRenderer&, MappedInputManager&)> directFactory;
  };

  enum Level { LEVEL_CATEGORIES, LEVEL_ENTRIES };

  Level level = LEVEL_CATEGORIES;
  int selCategory = 0;
  int selEntry = 0;
  std::vector<Category> categories;

  void buildCategories();
  void openCategory(int index);
  void backUp();
  void activateSelection();
  void moveSelection(int delta);

  int visibleRows() const;
  void drawListPage(int firstRow, int total, const char* title) const;
};