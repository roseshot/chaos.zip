#pragma once
#include "ui/state.hpp"
namespace chaoszip::ui {

LRESULT CALLBACK wnd(HWND, UINT, WPARAM, LPARAM);
inst::Request startup_request();
}
