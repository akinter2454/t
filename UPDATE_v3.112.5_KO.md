# v3.112.5 — GitHub Actions 회귀 검사 수정

v3.112.4의 게임 로직과 기존 저장 형식, 원형 UI, SD 규격은 변경하지 않았습니다. 펌웨어/설치기 버전 표시만 3.112.5로 변경했습니다.

- `test_info_sprites.py`: 삭제된 EXPLORE_START 대신 EXPLORE_COLLECT를 기준으로 실제 렌더러를 추출합니다. 일반/도전/탐험, 체육관/라이벌/보스/연전, 3지역 탐험, 보상 수령, 알 상태 제한, 복귀를 검사합니다.
- `verify_sprite_upgrade_v31040.py`, `verify_motion_fx_v31050.py`: 삭제된 보물상자 선택 대신 새 탐험/보상 흐름을 검사합니다. 기존 스프라이트 데이터 검사 유지.
- `verify_battle_qol_v31060.py`: 도전 배틀 종료 후 공통 허브로 돌아오는지 검사합니다.
- `verify_casual_energy.py`: 실시간과 공유 오프라인 성장 함수, 단일 선택 이벤트 구조를 검사합니다.
- `verify_pendulum_color.py`: DGI4 전체 ID 헤더 검사를 반영합니다.
- `tools/verify_ci_local.py`: GitHub Actions의 고유 회귀 검사 명령을 로컬 실행합니다. 생성 카탈로그가 없으면 관련 2개 검사를 DEFER로 명시합니다.

검증: 로컬 82개 중 80개 통과, 0개 실패, 2개 보류(외부 PMDCollab 카탈로그 생성 필요). ESP32 전체 컴파일, 실제 기기, 원격 GitHub Actions는 미검증입니다. 검사 단계는 삭제하거나 건너뛰도록 CI를 변경하지 않았습니다.

기존 저장소에 전체 소스를 덮어쓴 뒤 Actions를 다시 실행하세요. SD 카드 변경은 필요하지 않습니다. 펌웨어 BIN은 기존 Actions에서 생성해야 합니다.
