-- #########################################################
-- Playerbots - Add rpg status go city texts
-- Localized for all WotLK locales (koKR, frFR, deDE, zhCN,
-- zhTW, esES, esMX, ruRU)
-- #########################################################

DELETE FROM ai_playerbot_texts WHERE name IN (
    'rpg_no_city_error',
    'rpg_unknown_status_error'
);
DELETE FROM ai_playerbot_texts_chance WHERE name IN (
    'rpg_no_city_error',
    'rpg_unknown_status_error'
);

-- rpg_no_city_error
INSERT INTO `ai_playerbot_texts`
    (`id`, `name`, `text`, `say_type`, `reply_type`,
     `text_loc1`, `text_loc2`, `text_loc3`, `text_loc4`,
     `text_loc5`, `text_loc6`, `text_loc7`, `text_loc8`)
VALUES (
    1968,
    'rpg_no_city_error',
    'No city destination available.',
    0, 0,
    '갈 수 있는 도시가 없습니다.',
    'Aucune ville de destination disponible.',
    'Kein Stadtziel verfügbar.',
    '没有可用的城市目的地。',
    '沒有可用的城市目的地。',
    'No hay ninguna ciudad de destino disponible.',
    'No hay ninguna ciudad de destino disponible.',
    'Нет доступного города для путешествия.');

INSERT INTO ai_playerbot_texts_chance (name, probability) VALUES ('rpg_no_city_error', 100);

-- rpg_unknown_status_error: re-inserted with 'go city' in the option list.
-- Option keywords stay in English because they are the actual command
-- tokens parsed by NewRpgInfo::StatusFromString
INSERT INTO `ai_playerbot_texts`
    (`id`, `name`, `text`, `say_type`, `reply_type`,
     `text_loc1`, `text_loc2`, `text_loc3`, `text_loc4`,
     `text_loc5`, `text_loc6`, `text_loc7`, `text_loc8`)
VALUES (
    1766,
    'rpg_unknown_status_error',
    'Unknown rpg status. Options: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    0, 0,
    '알 수 없는 RPG 상태입니다. 옵션: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    'Statut RPG inconnu. Options: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    'Unbekannter RPG-Status. Optionen: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    '未知的RPG状态。选项: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather。',
    '未知的RPG狀態。選項: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather。',
    'Estado RPG desconocido. Opciones: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    'Estado RPG desconocido. Opciones: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.',
    'Неизвестный RPG-статус. Опции: idle, rest, wander random, wander npc, go grind, go camp, do quest [<id>], travel flight, go city, outdoor pvp, do gather.');

INSERT INTO ai_playerbot_texts_chance (name, probability) VALUES ('rpg_unknown_status_error', 100);
