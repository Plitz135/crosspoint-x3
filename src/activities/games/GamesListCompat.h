#pragma once

#include <functional>
#include <string>

#include <GfxRenderer.h>

#include "components/UITheme.h"
#include "fontIds.h"

// ---------------------------------------------------------------------------
// drawListCompat: Biscuit's BaseTheme::drawList (title/subtitle subset) for
// games ported onto CrossPoint 2.1.x, whose theme system no longer provides
// drawList. Reproduces the behavior 1:1 for the calls the games make:
// paginated rows, inverted selection band, truncated title/subtitle rows.
// ---------------------------------------------------------------------------
inline void drawListCompat(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                           const std::function<std::string(int)>& rowTitle,
                           const std::function<std::string(int)>& rowSubtitle = nullptr) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int rowHeight = rowSubtitle ? metrics.listWithSubtitleRowHeight : metrics.listRowHeight;
  const int pageItems = rowHeight > 0 ? rect.height / rowHeight : 0;
  if (pageItems <= 0 || itemCount <= 0) return;

  // Page arrows when the list spans more than one page
  const int totalPages = (itemCount + pageItems - 1) / pageItems;
  if (totalPages > 1) {
    constexpr int indicatorWidth = 20;
    constexpr int arrowSize = 6;
    constexpr int margin = 15;
    const int centerX = rect.x + rect.width - indicatorWidth / 2 - margin;
    const int indicatorTop = rect.y;
    const int indicatorBottom = rect.y + rect.height - arrowSize;
    for (int i = 0; i < arrowSize; ++i) {
      const int lineWidth = 1 + i * 2;
      const int startX = centerX - i;
      renderer.drawLine(startX, indicatorTop + i, startX + lineWidth - 1, indicatorTop + i);
    }
    for (int i = 0; i < arrowSize; ++i) {
      const int lineWidth = 1 + (arrowSize - 1 - i) * 2;
      const int startX = centerX - (arrowSize - 1 - i);
      renderer.drawLine(startX, indicatorBottom - arrowSize + 1 + i, startX + lineWidth - 1,
                        indicatorBottom - arrowSize + 1 + i);
    }
  }

  const int contentWidth = rect.width - 5;
  if (selectedIndex >= 0) {
    renderer.fillRect(0, rect.y + selectedIndex % pageItems * rowHeight - 2, rect.width, rowHeight);
  }
  const int pageStartIndex = selectedIndex / pageItems * pageItems;
  for (int i = pageStartIndex; i < itemCount && i < pageStartIndex + pageItems; i++) {
    const int itemY = rect.y + (i % pageItems) * rowHeight;
    const int textWidth = contentWidth - metrics.contentSidePadding * 2;

    auto itemName = rowTitle(i);
    const int font = rowSubtitle ? UI_12_FONT_ID : UI_10_FONT_ID;
    auto truncated = renderer.truncatedText(font, itemName.c_str(), textWidth);
    renderer.drawText(font, rect.x + metrics.contentSidePadding, itemY, truncated.c_str(), i != selectedIndex);

    if (rowSubtitle) {
      auto subtitleText = rowSubtitle(i);
      auto truncatedSub = renderer.truncatedText(UI_10_FONT_ID, subtitleText.c_str(), textWidth);
      renderer.drawText(UI_10_FONT_ID, rect.x + metrics.contentSidePadding, itemY + 30, truncatedSub.c_str(),
                        i != selectedIndex);
    }
  }
}