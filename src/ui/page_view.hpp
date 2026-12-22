#pragma once

#include <gtk/gtk.h>

#include <functional>

namespace ag::ui {
class PageView;
}

struct AgPageView {
    GtkWidget parent_instance;
    ag::ui::PageView* impl;
};

struct AgPageViewClass {
    GtkWidgetClass parent_class;
};

extern "C" GType ag_page_view_get_type(void);

#define AG_TYPE_PAGE_VIEW (ag_page_view_get_type())
#define AG_PAGE_VIEW(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), AG_TYPE_PAGE_VIEW, AgPageView))
#define AG_IS_PAGE_VIEW(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), AG_TYPE_PAGE_VIEW))

namespace ag::ui {

// A minimal custom GtkWidget that paints through GtkSnapshot (so page renders
// go straight from GdkTexture to the renderer) and forwards pointer input.
class PageView {
public:
    struct Callbacks {
        std::function<void(GtkSnapshot*, double width, double height)> draw;
        std::function<void(double x, double y, int n_press)> press;
        std::function<void(double x, double y)> release;
        std::function<void(double x, double y)> motion;
        std::function<bool(double dx, double dy, GdkModifierType state)> scroll;
    };

    explicit PageView(Callbacks callbacks);
    ~PageView();

    PageView(const PageView&) = delete;
    PageView& operator=(const PageView&) = delete;

    GtkWidget* create_widget();
    GtkWidget* widget() const { return widget_; }
    void set_content_size(int width, int height);
    void queue_draw();
    void grab_focus();
    int device_scale() const;

    int content_width() const { return content_width_; }
    int content_height() const { return content_height_; }
    void dispatch_draw(GtkSnapshot* snapshot);
    void dispatch_press(double x, double y, int n_press);
    void dispatch_release(double x, double y);
    void dispatch_motion(double x, double y);
    bool dispatch_scroll(double dx, double dy, GdkModifierType state);

private:
    Callbacks callbacks_;
    GtkWidget* widget_ = nullptr;
    int content_width_ = 0;
    int content_height_ = 0;
};

}  // namespace ag::ui
