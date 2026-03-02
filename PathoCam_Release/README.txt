=====================================
  PathoCam v1.2.0 - WSI Scanner
=====================================

Ung dung quet va xem anh Whole Slide Image (WSI) cho kinh hien vi.

=====================
  CAI DAT LAN DAU
=====================

1. Chay "Install_Prerequisites.bat" (click chuot phai -> Run as Administrator)
   - Cai dat Visual C++ Runtime (chi can 1 lan)
   
2. Sau khi cai dat xong, co the su dung ngay.

=====================
  SU DUNG
=====================

** Ung dung chinh (GUI - Quet anh) **
  - Chay "PathoCam.bat" de mo ung dung
  - Ket noi camera USB microscope
  - Click "Start Scanning" roi di chuyen stage tu tu
  - Click "Save" de xuat anh (SVS hoac OME-TIFF)

** Xem anh tren Web (IIIF Viewer) **
  - Bo file .svs hoac .tiff vao thu muc "samples"
  - Chay "StartServer.bat"
  - Trinh duyet se tu dong mo tai http://localhost:8080
  - Hoac keo tha file/thu muc vao StartServer.bat

=====================
  CAU TRUC THU MUC
=====================

  PathoCam_Release/
  |-- PathoCam.bat           <- Chay ung dung chinh
  |-- StartServer.bat        <- Chay server xem anh web  
  |-- Install_Prerequisites.bat  <- Cai dat VC++ Runtime
  |-- README.txt             <- File nay
  |-- bin/                   <- Chuong trinh va thu vien
  |-- web/                   <- Giao dien web viewer
  |-- samples/               <- Dat file anh (.svs, .tiff) tai day
  |-- redist/                <- Bo cai dat VC++ Runtime

=====================
  YEU CAU HE THONG
=====================

  - Windows 10/11 64-bit
  - RAM: 4GB toi thieu (khuyen nghi 8GB+)
  - Camera: ToupCam E3ISPM09000KPA (de quet anh)
  - Visual C++ Redistributable 2015-2022
    (da co san trong thu muc redist/, hoac tai tu:
     https://aka.ms/vs/17/release/vc_redist.x64.exe)

=====================
  PHIM TAT (Web Viewer)
=====================

  +/-     : Zoom in/out
  Home    : Reset view
  F       : Fullscreen
  N       : Bat/tat minimap
  M       : Do khoang cach
  ?       : Hien phim tat

=====================
  XU LY LOI
=====================

  * Khong mo duoc ung dung:
    -> Chay Install_Prerequisites.bat truoc
    
  * Loi "Missing DLL":
    -> Tai lai goi cai dat day du
    
  * Camera khong nhan:
    -> Kiem tra ket noi USB
    -> Cai driver ToupCam tai: https://www.toupcam.com/downloads/

  * Server khong chay:
    -> Kiem tra port 8080 co bi chiem khong
    -> Thu doi port: wsi_server.exe -p 9090 -d samples

=====================
  THONG TIN
=====================

  Phien ban: 1.2.0
  Ngay: 2026-02-27
  Tac gia: PathoCam Team
