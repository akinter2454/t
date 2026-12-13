# v3.112.7 — Arduino 자동 함수 원형 선언 컴파일 수정

v3.112.6의 게임 동작 및 데이터를 그대로 보존합니다.

- Arduino의 .ino 자동 함수 원형 생성 시 `ChallengeRoute`, `AdventureButton`이 먼저 선언되지 않아 컴파일러가 타입을 찾지 못하는 오류를 수정했습니다. `sketch_types.h`를 포함해 스케치 내부 타입을 미리 선언하고 `nextChallenge`, `exploreRegionButton`의 명시적 원형도 추가했습니다. 같은 구조의 `adventureEntryButton`, `digiCacheFor` 역시 확인했습니다.
- 루트와 `firmware_source/TamaPoke.ino`를 일치시켰습니다. 기존 스프라이트, 게임 로직, 저장 형식, 훈련, 성장 속도 및 원형 화면 배치는 변경하지 않았습니다.
- `tools/verify_sketch_prototypes.py`는 스케치에서 사용자 정의 타입을 사용하는 함수 원형을 추출해 g++로 Arduino식 조기 원형 선언을 재현합니다. 헤더 없는 상태의 실패와 헤더 포함 상태의 성공을 검사합니다. 실제 Arduino 전처리 또는 전체 ESP32 컴파일은 아닙니다.
- Actions에서 컴파일 실패 시 `TamaPoke-compiler-error-log` 아티팩트로 전체 `build/compile.log`를 남기도록 수정했습니다.

## 적용
전체 소스의 TamaPoke 폴더 내부 파일을 기존 저장소 루트에 덮어쓰고, 새 `sketch_types.h`, `tools/verify_sketch_prototypes.py`, 숨김 폴더 `.github/workflows/main.yml`을 포함하여 커밋/푸시하십시오. 새 커밋에서 Run workflow를 실행하십시오. SD 카드 변경은 필요 없습니다.

## 검증 한계
실제 Arduino CLI 및 ESP32 코어가 설치되지 않았으며 다운로드 서버 DNS 접근도 실패하여 실제 펌웨어 컴파일 및 실기 검증은 하지 못했습니다. 검증 범위 및 결과는 VALIDATION_v3.112.7.txt를 참조하십시오.
