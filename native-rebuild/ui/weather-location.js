export const isGeoWeatherCity = value => typeof value === 'string' && /^geo-[1-9][0-9]{0,9}$/.test(value);

let locations;
export function loadWeatherLocations() {
  if (!locations) {
    locations = fetch(new URL('./assets/weather/locations.json', import.meta.url))
      .then(response => {
        if (!response.ok) throw new Error('Weather city directory unavailable');
        return response.json();
      })
      .then(rows => {
        if (!Array.isArray(rows)) throw new Error('Invalid weather city directory');
        return rows.filter(row => Array.isArray(row) && [4,7].includes(row.length) && isGeoWeatherCity(row[0]) &&
          row.slice(1).every(value => typeof value === 'string') && row[1]);
      })
      .catch(error => {
        locations = undefined;
        throw error;
      });
  }
  return locations;
}

const legacyCityIds = {
  beijing:'geo-1816670', shanghai:'geo-1796236', guangzhou:'geo-1809858',
  shenzhen:'geo-1795565', hangzhou:'geo-1808926', chengdu:'geo-1815286',
  wuhan:'geo-1791247', nanjing:'geo-1799962', zhengzhou:'geo-1784658',
};

const catalogs = new WeakMap();
export function weatherLocationCatalog(rows) {
  if (catalogs.has(rows)) return catalogs.get(rows);
  const compare = (a,b) => a.localeCompare(b,'zh-CN');
  const provinces = new Map(), byId = new Map();
  for (const row of rows) {
    const [id, , , , province, city, level] = row;
    if (!province || !['province','city','district'].includes(level) || (level!=='province'&&!city)) continue;
    byId.set(id,row);
    if (!provinces.has(province)) provinces.set(province,{name:province,cities:new Map(),row:null});
    const group = provinces.get(province);
    if (level==='province') { group.row ??= row; continue; }
    if (!group.cities.has(city)) group.cities.set(city,{name:city,districts:[],row:null});
    const cityGroup = group.cities.get(city);
    if (level==='city') cityGroup.row ??= row;
    else cityGroup.districts.push(row);
  }
  for (const province of provinces.values()) {
    province.cities = new Map([...province.cities].sort(([a],[b])=>compare(a,b)));
    for (const city of province.cities.values()) city.districts.sort((a,b)=>compare(a[1],b[1]));
  }
  const catalog = {
    provinces:new Map([...provinces].sort(([a],[b])=>compare(a,b))),
    locate: id => byId.get(Object.hasOwn(legacyCityIds,id) ? legacyCityIds[id] : id),
  };
  catalogs.set(rows,catalog);
  return catalog;
}

const normalize = value => value.normalize('NFKD').replace(/\p{M}/gu, '').toLowerCase();
const compact = value => value.replace(/[\s·,，/]+/g, '');
const searchIndices = new WeakMap();

function indexLocations(rows) {
  let index = searchIndices.get(rows);
  if (!index) {
    index = rows.map(row => {
      const [, name, region, latinName] = row;
      const city = normalize(name), latin = normalize(latinName);
      const districts = normalize(region).split(/\s*·\s*/);
      const variants = [city, latin, ...districts, districts.join(' ') + city,
        ...districts.map(district => district + city)];
      return {row, city, latin, variants: variants.map(compact)};
    });
    searchIndices.set(rows, index);
  }
  return index;
}

export function findWeatherLocations(rows, query) {
  const queryText = normalize(query.trim());
  const words = queryText.split(/\s+/).map(compact).filter(Boolean);
  if (!words.length) return [];
  const groups = [[], [], []];
  for (const {row, city, latin, variants} of indexLocations(rows)) {
    if (!words.every(word => variants.some(candidate => candidate.includes(word)))) continue;
    const group = city === queryText || latin === queryText ? 0
      : city.startsWith(queryText) || latin.startsWith(queryText) ? 1 : 2;
    if (groups[group].length < 12) groups[group].push(row);
  }
  return groups.flat().slice(0, 12);
}
