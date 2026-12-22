#pragma once

#include <gtk/gtk.h>

#include <memory>

#include "core/render_types.hpp"

namespace ag::ui {

inline GdkTexture* texture_from_render(const std::shared_ptr<const ag::RenderResult>& render) {
    if (!render || !render->ok()) return nullptr;
    auto* holder = new std::shared_ptr<const ag::RenderResult>(render);
    GBytes* bytes = g_bytes_new_with_free_func(
        render->rgba.data(), render->rgba.size(),
        +[](gpointer data) { delete static_cast<std::shared_ptr<const ag::RenderResult>*>(data); }, holder);
    GdkTexture* texture = gdk_memory_texture_new(render->width, render->height, GDK_MEMORY_R8G8B8A8, bytes,
                                                 static_cast<gsize>(render->width) * 4);
    g_bytes_unref(bytes);
    return texture;
}

}  // namespace ag::ui
