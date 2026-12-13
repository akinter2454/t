#pragma once
// Digital Monster X routes, indexed by Digimon ID minus DMX_FIRST_ID.
// Dex numbers are from the individual version. Targets are DMX-relative offsets.
static constexpr uint16_t DMX_FIRST_ID = 458;
static constexpr uint16_t DMX_WARGREYMON_X = 485;
static constexpr uint16_t DMX_METALGARURUMON_X = 494;
static constexpr uint16_t DMX_OMEGAMON_X_XA = 497;
static constexpr uint16_t DMX_OMEGAMON_X_XB = 574;
static constexpr uint8_t DMX_JOGRESS_LEVEL = 55;
struct DmxRoute {
  uint8_t dexNumber;
  uint8_t count;
  uint8_t targets[5];
};
static const DmxRoute DMX_ROUTES[] = {
  {1, 1, {1}},  // 458 XA Puttimon
  {2, 3, {3, 4, 2}},  // 459 XA Tokomon X
  {3, 3, {10, 12, 8}},  // 460 XA Renamon X
  {4, 3, {9, 11, 12}},  // 461 XA Agumon X
  {5, 3, {9, 10, 12}},  // 462 XA Herissmon
  {3, 3, {13, 15, 108}},  // 463 XB Dracomon X
  {4, 3, {14, 107, 108}},  // 464 XB Gabumon X
  {5, 3, {15, 14, 108}},  // 465 XB Sistermon Blanc
  {6, 4, {16, 20, 21, 17}},  // 466 XA Leomon X
  {7, 3, {17, 20, 21}},  // 467 XA Tyranomon X
  {8, 3, {18, 16, 19}},  // 468 XA Sangloupmon
  {9, 3, {21, 19, 17}},  // 469 XA Tobucatmon
  {10, 3, {16, 18, 19}},  // 470 XA Damemon
  {6, 4, {22, 24, 109, 110}},  // 471 XB Growmon X
  {7, 3, {23, 22, 110}},  // 472 XB Rhinomon X
  {8, 3, {24, 23, 25}},  // 473 XB Sistermon Ciel
  {11, 5, {26, 28, 30, 32, 34}},  // 474 XA Cerberumon X
  {12, 4, {27, 30, 31, 34}},  // 475 XA MetalGreymon X
  {13, 5, {27, 29, 32, 33, 34}},  // 476 XA Lucemon Falldown Mode
  {14, 4, {28, 31, 26, 34}},  // 477 XA SkullBaluchimon
  {15, 5, {26, 32, 34, 29, 27}},  // 478 XA MetalTyranomon X
  {16, 4, {31, 32, 34, 28}},  // 479 XA Yatagaramon
  {11, 5, {38, 35, 111, 113, 115}},  // 480 XB MegaloGrowlmon X
  {12, 4, {36, 111, 112, 115}},  // 481 XB WereGarurumon X
  {13, 5, {37, 36, 113, 115, 35}},  // 482 XB Cho-Hakkaimon
  {14, 4, {114, 37, 112, 115}},  // 483 XB Lilimon X
  {17, 2, {42, 41}},  // 484 XA Sleipmon X
  {18, 0, {}},  // 485 XA WarGreymon X
  {19, 1, {43}},  // 486 XA Sakuyamon X
  {20, 1, {40}},  // 487 XA Beelzebumon X
  {21, 1, {41}},  // 488 XA JESmon X
  {22, 1, {43}},  // 489 XA Valdurmon
  {23, 1, {40}},  // 490 XA BelialVamdemon
  {24, 1, {42}},  // 491 XA Rafflesimon
  {25, 0, {}},  // 492 XA PlatinomNumemon
  {17, 2, {44, 118}},  // 493 XB Craniummon X
  {18, 0, {}},  // 494 XB MetalGarurumon X
  {19, 1, {117}},  // 495 XB BeelStarmon X
  {20, 1, {119}},  // 496 XB Megidramon X
  {26, 0, {}},  // 497 XA Omegamon X
  {27, 0, {}},  // 498 XA Diablomon X
  {28, 0, {}},  // 499 XA Alphamon
  {29, 0, {}},  // 500 XA Minervamon X
  {30, 0, {}},  // 501 XA Dukemon X
  {29, 0, {}},  // 502 XB LordKnightmon X
  {1, 1, {46}},  // 503 XC Kiimon
  {2, 5, {47, 48, 51, 49, 50}},  // 504 XC Yaamon
  {3, 4, {55, 57, 59, 58}},  // 505 XC Agumon Black X
  {4, 3, {56, 57, 58}},  // 506 XC Gomamon X
  {5, 5, {57, 60, 59, 61, 58}},  // 507 XC Kokuwamon X
  {6, 3, {57, 60, 59}},  // 508 XC Herissmon
  {7, 3, {55, 61, 59}},  // 509 XC Duskmon
  {3, 4, {62, 64, 125, 124}},  // 510 XD Impmon X
  {4, 3, {63, 64, 124}},  // 511 XD Plotmon X
  {5, 5, {64, 126, 125, 127, 124}},  // 512 XD Otamamon X
  {8, 4, {65, 69, 68, 70}},  // 513 XC DarkTyranomon X
  {9, 3, {66, 70, 67}},  // 514 XC Mantaraymon X
  {10, 3, {67, 70, 69}},  // 515 XC Kuwagamon X
  {11, 3, {68, 69, 70}},  // 516 XC Allomon X
  {12, 5, {72, 65, 67, 66, 68}},  // 517 XC Numemon X
  {13, 5, {72, 65, 68, 71, 70}},  // 518 XC Filmon
  {14, 5, {71, 66, 67, 72, 70}},  // 519 XC Velgrmon
  {8, 4, {73, 128, 76, 129}},  // 520 XD Ogremon X
  {9, 3, {74, 129, 75}},  // 521 XD Nefertimon X
  {10, 3, {75, 129, 128}},  // 522 XD Seadramon X
  {15, 5, {77, 80, 85, 84, 86}},  // 523 XC MetalGreymon Virus X
  {16, 4, {78, 79, 82, 83}},  // 524 XC LadyDevimon X
  {17, 4, {79, 82, 83, 85}},  // 525 XC Okuwamon X
  {18, 5, {80, 81, 84, 85, 86}},  // 526 XC Triceramon X
  {19, 5, {79, 78, 85, 83, 82}},  // 527 XC Mammon X
  {20, 5, {84, 77, 89, 88, 81}},  // 528 XC MameTyramon
  {21, 5, {77, 79, 87, 89, 82}},  // 529 XC Stiffilmon
  {22, 5, {78, 80, 88, 89, 83}},  // 530 XC KaiserLeomon
  {15, 5, {91, 92, 137, 135, 132}},  // 531 XD Vamdemon X
  {16, 4, {92, 94, 133, 134}},  // 532 XD Mephismon X
  {17, 3, {93, 132, 136}},  // 533 XD MegaSeadramon X
  {18, 5, {94, 132, 136, 137, 91}},  // 534 XD MetalFantomon
  {23, 3, {95, 100, 98}},  // 535 XC BlackWarGreymon X
  {24, 2, {96, 98}},  // 536 XC Ophanimon Falldown Mode X
  {25, 2, {97, 98}},  // 537 XC GrandisKuwagamon
  {26, 2, {97, 98}},  // 538 XC UltimateBrachiomon
  {27, 2, {95, 99}},  // 539 XC Chaosdramon X
  {28, 2, {96, 98}},  // 540 XC Rosemon X
  {29, 1, {90}},  // 541 XC BeelStarmon X
  {30, 2, {95, 99}},  // 542 XC PrinceMamemon X
  {31, 2, {97, 98}},  // 543 XC SkullMammon X
  {32, 2, {96, 98}},  // 544 XC MetalPiranimon
  {33, 2, {100, 99}},  // 545 XC Rasenmon Fury Mode
  {34, 2, {101, 90}},  // 546 XC Raihimon
  {35, 2, {102, 98}},  // 547 XC Bagramon
  {40, 1, {99}},  // 548 XC Beelzebumon X
  {23, 3, {103, 147, 142}},  // 549 XD DarkKnightmon X
  {24, 2, {104, 142}},  // 550 XD Cherubimon Vice X
  {25, 2, {141, 142}},  // 551 XD GigaSeadramon
  {26, 2, {141, 142}},  // 552 XD Dinorexmon
  {36, 0, {}},  // 553 XC Demon X
  {37, 0, {}},  // 554 XC Lilithmon X
  {38, 0, {}},  // 555 XC Leviamon X
  {39, 0, {}},  // 556 XC Barbamon X
  {41, 0, {}},  // 557 XC Diablomon X
  {42, 0, {}},  // 558 XC Rasenmon
  {43, 0, {}},  // 559 XC AncientSphinxmon
  {44, 0, {}},  // 560 XC DarknessBagramon
  {36, 0, {}},  // 561 XD Lucemon X
  {37, 0, {}},  // 562 XD Belphemon X
  {1, 1, {106}},  // 563 XB Puttimon
  {2, 3, {5, 6, 7}},  // 564 XB Tokomon X
  {9, 3, {24, 23, 110}},  // 565 XB Tobucatmon
  {10, 3, {22, 24, 25}},  // 566 XB Damemon
  {15, 4, {38, 36, 35, 113}},  // 567 XB MetalTyranomon X
  {16, 2, {37, 113}},  // 568 XB Yatagaramon
  {21, 1, {118}},  // 569 XB JESmon X
  {22, 0, {}},  // 570 XB Valdurmon
  {23, 1, {117}},  // 571 XB BelialVamdemon
  {24, 1, {44}},  // 572 XB Rafflesimon
  {25, 0, {}},  // 573 XB PlatinomNumemon
  {26, 0, {}},  // 574 XB Omegamon X
  {27, 0, {}},  // 575 XB Diablomon X
  {28, 0, {}},  // 576 XB Alphamon
  {30, 0, {}},  // 577 XB Dukemon X
  {1, 1, {121}},  // 578 XD Kiimon
  {2, 5, {123, 54, 52, 53, 122}},  // 579 XD Yaamon
  {6, 3, {63, 126, 125}},  // 580 XD Herissmon
  {7, 3, {62, 127, 125}},  // 581 XD Duskmon
  {11, 2, {76, 129}},  // 582 XD Allomon X
  {12, 5, {131, 73, 75, 74, 76}},  // 583 XD Numemon X
  {13, 5, {131, 73, 75, 130, 129}},  // 584 XD Filmon
  {14, 5, {130, 74, 76, 131, 129}},  // 585 XD Velgrmon
  {19, 5, {93, 92, 136, 134, 133}},  // 586 XD Mammon X
  {20, 5, {91, 137, 140, 139, 132}},  // 587 XD MameTyramon
  {21, 5, {91, 93, 138, 140, 133}},  // 588 XD Stiffilmon
  {22, 5, {92, 94, 139, 140, 134}},  // 589 XD KaiserLeomon
  {27, 2, {103, 144}},  // 590 XD Chaosdramon X
  {28, 2, {104, 142}},  // 591 XD Rosemon X
  {29, 1, {143}},  // 592 XD BeelStarmon X
  {30, 2, {103, 144}},  // 593 XD PrinceMamemon X
  {31, 2, {141, 142}},  // 594 XD SkullMammon X
  {32, 2, {104, 142}},  // 595 XD MetalPiranimon
  {33, 2, {145, 144}},  // 596 XD Rasenmon Fury Mode
  {34, 2, {146, 143}},  // 597 XD Raihimon
  {35, 2, {147, 142}},  // 598 XD Bagramon
  {38, 0, {}},  // 599 XD Leviamon X
  {39, 0, {}},  // 600 XD Barbamon X
  {40, 1, {144}},  // 601 XD Beelzebumon X
  {41, 0, {}},  // 602 XD Diablomon X
  {42, 0, {}},  // 603 XD Rasenmon
  {43, 0, {}},  // 604 XD AncientSphinxmon
  {44, 0, {}},  // 605 XD DarknessBagramon
};
static_assert(sizeof(DMX_ROUTES) / sizeof(DMX_ROUTES[0]) == DIGI_SPECIES_COUNT - DMX_FIRST_ID, "DMX route table mismatch");
