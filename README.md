# Mey

Mey là tiện ích cho Windows 10 và 11 (64-bit) giúp điều khiển con trỏ, nhấp và cuộn chuột bằng bàn phím. Ứng dụng chạy trong khay hệ thống.

## Build từ mã nguồn

1. Trong terminal **MSYS2 UCRT64**, cài bộ công cụ MinGW-w64:

   ```sh
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-binutils
   ```

2. Thêm thư mục `ucrt64\bin` của MSYS2 vào `PATH` để PowerShell tìm được `g++` và `windres`.
3. Mở PowerShell tại thư mục repo rồi build và chạy:

   ```powershell
   powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\build.ps1
   .\dist\Mey.exe
   ```

## Sử dụng

Mouse Mode mặc định tắt khi mở Mey. Bấm `Ctrl trái` + `Alt trái` + `M` hoặc nhấp vào biểu tượng Mey trong khay hệ thống để bật hoặc tắt chế độ.

| Phím trong Mouse Mode | Thao tác |
| --- | --- |
| `↑` `↓` `←` `→` | Di chuyển con trỏ |
| `Ctrl phải` | Nhấp chuột trái. Giữ phím để kéo thả. |
| `Shift phải` | Nhấp chuột phải khi thả phím |
| Giữ `Shift phải` + phím mũi tên | Cuộn dọc hoặc ngang |

Nhấp chuột phải vào biểu tượng Mey và chọn **Settings** để chỉnh tốc độ con trỏ, gia tốc, tỷ lệ di chuyển ngang/dọc, tốc độ cuộn và tùy chọn khởi động cùng Windows. Mey tự tắt Mouse Mode khi nhận diện trò chơi đang chạy ở cửa sổ hiện tại. Có thể bổ sung game trong **Settings**, mỗi dòng một tên hoặc đường dẫn `.exe`.
