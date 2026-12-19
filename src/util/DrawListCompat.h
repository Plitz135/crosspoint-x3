#pragma once

#include <functional>
#include <string>

#include <GfxRenderer.h>

#include "components/themes/BaseTheme.h"  // UIIcon
#include "components/UITheme.h"
#include "fontIds.h"

// ---------------------------------------------------------------------------
// drawPopupCompat / drawSpinnerCompat: replicas of Biscuit's BaseTheme::drawPopup
// and ::drawSpinner, which CrossPoint 2.1.x's theme system does not provide.
// Ported 1:1 from Biscuit's BaseTheme.cpp implementations.
// ---------------------------------------------------------------------------
inline Rect drawPopupCompat(const GfxRenderer& renderer, const char* message) {
  constexpr int margin = 15;
  constexpr int y = 60;
  const int textWidth = renderer.getTextWidth(UI_12_FONT_ID, message, EpdFontFamily::BOLD);
  const int textHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int w = textWidth + margin * 2;
  const int h = textHeight + margin * 2;
  const int x = (renderer.getScreenWidth() - w) / 2;

  renderer.fillRect(x - 2, y - 2, w + 4, h + 4, true);  // frame thickness 2
  renderer.fillRect(x, y, w, h, false);

  const int textX = x + (w - textWidth) / 2;
  const int textY = y + margin - 2;
  renderer.drawText(UI_12_FONT_ID, textX, textY, message, true, EpdFontFamily::BOLD);
  renderer.displayBuffer();
  return Rect{x, y, w, h};
}

inline void drawSpinnerCompat(const GfxRenderer& renderer, int centerX, int centerY, const char* label, int frame) {
  if (label && label[0] != '\0') {
    const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, label);
    renderer.drawText(UI_10_FONT_ID, centerX - textWidth / 2, centerY - 22, label);
  }

  // Dot drawing helper: filled disk or outlined circle, ~10px diameter
  auto drawDot = [&](int cx, int cy, bool filled) {
    static constexpr int hw[5] = {3, 4, 4, 4, 3};
    for (int i = 0; i < 5; i++) {
      const int dy = i - 2;
      const int w = hw[i];
      if (filled || i == 0 || i == 4) {
        renderer.drawLine(cx - w, cy + dy, cx + w, cy + dy, true);
      } else {
        renderer.drawPixel(cx - w, cy + dy, true);
        renderer.drawPixel(cx + w, cy + dy, true);
      }
    }
  };

  const int activeDot = ((frame % 3) + 3) % 3;
  const int dotCentersX[3] = {centerX - 14, centerX, centerX + 14};
  for (int i = 0; i < 3; i++) {
    drawDot(dotCentersX[i], centerY, i == activeDot);
  }
}

// ---------------------------------------------------------------------------
// drawListCompat: 1:1 replica of Biscuit's BaseTheme::drawList for games and
// security apps ported onto CrossPoint 2.1.x, whose theme system no longer
// provides drawList. Reproduces paginated rows, inverted selection band and
// truncated title/subtitle rows. rowIcon is accepted but NOT drawn — Biscuit's
// drawList never drew icons either. rowValue renders right-aligned like the
// original. highlightValue is accepted for signature parity and ignored.
// ---------------------------------------------------------------------------
inline void drawListCompat(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                           const std::function<std::string(int)>& rowTitle,
                           const std::function<std::string(int)>& rowSubtitle = nullptr,
                           const std::function<UIIcon(int)>& rowIcon = nullptr,
                           const std::function<std::string(int)>& rowValue = nullptr,
                           bool highlightValue = false) {
  (void)rowIcon;
  (void)highlightValue;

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
    const int textWidth = contentWidth - metrics.contentSidePadding * 2 - (rowValue ? 60 : 0);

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

    if (rowValue) {
      auto valueText = rowValue(i);
      const int valueWidth = renderer.getTextWidth(UI_10_FONT_ID, valueText.c_str());
      renderer.drawText(UI_10_FONT_ID, rect.x + contentWidth - metrics.contentSidePadding - valueWidth, itemY,
                        valueText.c_str(), i != selectedIndex);
    }
  }
}