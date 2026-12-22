#include "ui/page_view.hpp"

namespace ag::ui {

PageView::PageView(Callbacks callbacks) : callbacks_(std::move(callbacks)) {}

PageView::~PageView() {
    if (widget_ != nullptr) {
        g_object_remove_weak_pointer(G_OBJECT(widget_), reinterpret_cast<gpointer*>(&widget_));
        AG_PAGE_VIEW(widget_)->impl = nullptr;
        widget_ = nullptr;
    }
}

void PageView::dispatch_draw(GtkSnapshot* snapshot) {
    if (callbacks_.draw && widget_ != nullptr) {
        callbacks_.draw(snapshot, static_cast<double>(content_width_), static_cast<double>(content_height_));
    }
}

void PageView::dispatch_press(double x, double y, int n_press) {
    if (callbacks_.press) callbacks_.press(x, y, n_press);
}

void PageView::dispatch_release(double x, double y) {
    if (callbacks_.release) callbacks_.release(x, y);
}

void PageView::dispatch_motion(double x, double y) {
    if (callbacks_.motion) callbacks_.motion(x, y);
}

bool PageView::dispatch_scroll(double dx, double dy, GdkModifierType state) {
    return callbacks_.scroll ? callbacks_.scroll(dx, dy, state) : false;
}

void PageView::set_content_size(int width, int height) {
    if (width == content_width_ && height == content_height_) return;
    content_width_ = width;
    content_height_ = height;
    if (widget_ != nullptr) gtk_widget_queue_resize(widget_);
}

void PageView::queue_draw() {
    if (widget_ != nullptr) gtk_widget_queue_draw(widget_);
}

void PageView::grab_focus() {
    if (widget_ != nullptr) gtk_widget_grab_focus(widget_);
}

int PageView::device_scale() const {
    if (widget_ == nullptr) return 1;
    const int scale = gtk_widget_get_scale_factor(widget_);
    return scale > 0 ? scale : 1;
}

}  // namespace ag::ui

extern "C" {

G_DEFINE_TYPE(AgPageView, ag_page_view, GTK_TYPE_WIDGET)

static void ag_page_view_measure(GtkWidget* widget, GtkOrientation orientation, int for_size, int* minimum,
                                 int* natural, int* minimum_baseline, int* natural_baseline) {
    (void)for_size;
    auto* view = AG_PAGE_VIEW(widget)->impl;
    *minimum_baseline = -1;
    *natural_baseline = -1;
    const int horizontal = view != nullptr ? view->content_width() : 0;
    const int vertical = view != nullptr ? view->content_height() : 0;
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        *minimum = horizontal;
        *natural = horizontal;
    } else {
        *minimum = vertical;
        *natural = vertical;
    }
}

static void ag_page_view_snapshot(GtkWidget* widget, GtkSnapshot* snapshot) {
    auto* view = AG_PAGE_VIEW(widget)->impl;
    if (view != nullptr) view->dispatch_draw(snapshot);
}

static void ag_page_view_class_init(AgPageViewClass* klass) {
    auto* widget_class = GTK_WIDGET_CLASS(klass);
    widget_class->measure = ag_page_view_measure;
    widget_class->snapshot = ag_page_view_snapshot;
}

static void ag_page_view_init(AgPageView* self) {
    self->impl = nullptr;
    gtk_widget_set_focusable(GTK_WIDGET(self), TRUE);
}

}  // extern "C"

namespace ag::ui {

GtkWidget* PageView::create_widget() {
    GtkWidget* widget = GTK_WIDGET(g_object_new(ag_page_view_get_type(), nullptr));
    widget_ = widget;
    AG_PAGE_VIEW(widget)->impl = this;
    g_object_add_weak_pointer(G_OBJECT(widget), reinterpret_cast<gpointer*>(&widget_));

    auto* click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "pressed",
                     G_CALLBACK(+[](GtkGestureClick* gesture, int n_press, double x, double y, gpointer data) {
                         gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
                         static_cast<PageView*>(data)->dispatch_press(x, y, n_press);
                     }),
                     this);
    g_signal_connect(click, "released",
                     G_CALLBACK(+[](GtkGestureClick* gesture, int n_press, double x, double y, gpointer data) {
                         (void)n_press;
                         (void)gesture;
                         static_cast<PageView*>(data)->dispatch_release(x, y);
                     }),
                     this);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));

    auto* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion",
                     G_CALLBACK(+[](GtkEventControllerMotion* controller, double x, double y, gpointer data) {
                         (void)controller;
                         static_cast<PageView*>(data)->dispatch_motion(x, y);
                     }),
                     this);
    g_signal_connect(motion, "leave",
                     G_CALLBACK(+[](GtkEventControllerMotion* controller, gpointer data) {
                         (void)controller;
                         static_cast<PageView*>(data)->dispatch_motion(-1.0, -1.0);
                     }),
                     this);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(motion));

    auto* scroll = gtk_event_controller_scroll_new(static_cast<GtkEventControllerScrollFlags>(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE));
    g_signal_connect(scroll, "scroll",
                     G_CALLBACK(+[](GtkEventControllerScroll* controller, double dx, double dy, gpointer data) {
                         GdkModifierType state = static_cast<GdkModifierType>(0);
                         if (GdkEvent* event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller))) {
                             state = gdk_event_get_modifier_state(event);
                         }
                         return static_cast<PageView*>(data)->dispatch_scroll(dx, dy, state) ? TRUE : FALSE;
                     }),
                     this);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(scroll));
    return widget;
}

}  // namespace ag::ui
